#include "nova/editor/commands.hpp"
#include "nova/editor/field_overrides.hpp"
#include "nova/editor/guid_remap.hpp"
#include "nova/editor/snapshot_history.hpp"
#include "nova/editor/ui_layout.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

using namespace nova::editor;

namespace {

class CountingCommand final : public EditorCommand {
public:
    CountingCommand(std::string label, std::vector<std::string>& log)
        : label_(std::move(label)), log_(&log) {}

    void undo() override { log_->push_back("undo:" + label_); }
    void redo() override { log_->push_back("redo:" + label_); }
    [[nodiscard]] auto name() const -> std::string override { return label_; }
    [[nodiscard]] auto try_merge(EditorCommand&) -> bool override { return false; }

private:
    std::string label_;
    std::vector<std::string>* log_;
};

} // namespace

TEST_CASE("editor: execute runs redo, undo/redo round-trip in LIFO order") {
    CommandStack stack;
    std::vector<std::string> log;

    stack.execute(std::make_unique<CountingCommand>("a", log));
    stack.execute(std::make_unique<CountingCommand>("b", log));
    CHECK(stack.depth() == 2);
    CHECK(stack.can_undo());

    CHECK(stack.undo());
    CHECK(log == std::vector<std::string>{"redo:a", "redo:b", "undo:b"});
    CHECK(stack.can_redo());

    CHECK(stack.redo());
    CHECK(log == std::vector<std::string>{"redo:a", "redo:b", "undo:b", "redo:b"});

    CHECK_FALSE(stack.redo()); // redo consumed
    CHECK_FALSE(stack.can_redo());
    CHECK(stack.can_undo());
    CHECK(stack.undo_name() == "b"); // redo restored both steps
}

TEST_CASE("editor: a new execute discards the redo stack") {
    CommandStack stack;
    std::vector<std::string> log;
    stack.execute(std::make_unique<CountingCommand>("a", log));
    CHECK(stack.undo());
    CHECK(stack.can_redo());
    stack.execute(std::make_unique<CountingCommand>("b", log));
    CHECK_FALSE(stack.can_redo());
    CHECK(stack.depth() == 1);
}

TEST_CASE("editor: stack respects its maximum depth") {
    CommandStack stack{3};
    std::vector<std::string> log;
    for (const char* n : {"1", "2", "3", "4", "5"}) {
        stack.execute(std::make_unique<CountingCommand>(n, log));
    }
    CHECK(stack.depth() == 3);
    CHECK(stack.undo_name() == "5");
}

TEST_CASE("editor: PropertyCommand merges follow-ups sharing a tag") {
    CommandStack stack;
    std::string applied;

    auto set = [&](std::string v, std::uint64_t tag) {
        stack.execute(std::make_unique<PropertyCommand<std::string>>("move", applied, v,
            [&](const std::string& value) { applied = value; }, tag));
    };

    set("x1", 7);
    set("x2", 7);
    set("x3", 7);
    CHECK(stack.depth() == 1); // one drag = one undo step

    stack.undo();
    CHECK(applied.empty());
    stack.redo();
    CHECK(applied == "x3"); // redo applies the newest value

    set("y1", 8);
    CHECK(stack.depth() == 2); // different tag starts a new step
}

// ---- Studio layout: UI scale + persisted layout store ------------------------------------------

TEST_CASE("editor layout: UI scale follows resolution at 100% OS scale and respects OS DPI") {
    auto scale = [](float w, float h, float os, float pref = 0.875f) {
        return compute_ui_scale(UiScaleInput{w, h, os, pref});
    };
    // 1080p and 720p keep today's compact default.
    CHECK(scale(1920, 1080, 1.0f) == doctest::Approx(0.875f));
    CHECK(scale(1280, 720, 1.0f) == doctest::Approx(0.875f));
    // Higher resolutions at 100 % no longer leave tiny widgets in a sea of empty space.
    CHECK(scale(2560, 1440, 1.0f) == doctest::Approx(1.125f));
    CHECK(scale(3840, 2160, 1.0f) == doctest::Approx(1.5f));
    CHECK(scale(3440, 1440, 1.0f) == doctest::Approx(1.125f)); // ultrawide: height-limited
    // A configured OS scale wins (no double scaling on 4K @ 150 %) - identical to the previous formula.
    CHECK(scale(3840, 2160, 1.5f) == doctest::Approx(1.375f));
    CHECK(scale(1920, 1080, 1.25f) == doctest::Approx(1.125f));
    // Tiny windows shrink so a 1280x720 layout still fits; never below 0.6.
    CHECK(scale(1024, 600, 1.0f) < 0.875f);
    CHECK(scale(320, 200, 1.0f) == doctest::Approx(0.625f));
    // Always snapped to 1/8 steps.
    for (float w : {1366.0f, 1600.0f, 2560.0f, 3200.0f, 5120.0f}) {
        const float s = scale(w, w * 9.0f / 16.0f, 1.0f, 1.0f);
        CHECK(s * 8.0f == doctest::Approx(std::round(s * 8.0f)));
    }
}

TEST_CASE("editor layout: LayoutStore round-trips, ignores garbage and keeps unknown keys") {
    LayoutStore st;
    st.set_f32("dock.left_w", 276.5f);
    st.set_bool("panel.right_open", false);
    st.set_int("win.9.docked", 1);
    st.set_f32("bad key with spaces", 1.0f); // rejected
    CHECK(st.size() == 3u);

    const std::string text = st.serialize() + "garbage line\n=novalue\nfuture.key = hello\n  \n";
    const LayoutStore back = LayoutStore::parse(text);
    CHECK(back.get_f32("dock.left_w").value_or(0.0f) == doctest::Approx(276.5f));
    CHECK(back.get_bool("panel.right_open") == std::optional<bool>(false));
    CHECK(back.get_int("win.9.docked") == std::optional<int>(1));
    CHECK_FALSE(back.get_f32("missing").has_value());
    CHECK_FALSE(back.get_f32("future.key").has_value()); // non-numeric -> nullopt, not 0
    CHECK(back.serialize().find("future.key=hello") != std::string::npos); // preserved for newer builds

    const auto path = std::filesystem::temp_directory_path() / "nova_layout_test" / "layout.ini";
    REQUIRE(back.save(path));
    LayoutStore loaded;
    REQUIRE(loaded.load(path));
    CHECK(loaded.serialize() == back.serialize());
    std::error_code ec;
    std::filesystem::remove_all(path.parent_path(), ec);
}

// ---- Phase 3: value-based undo history + guid index remapping -------------------------------------------

TEST_CASE("editor.snapshot_history: a drag over many frames is one step; pauses split steps") {
    SnapshotHistory h;
    h.reset("v0");
    CHECK_FALSE(h.observe("v0", "noop")); // unchanged frames record nothing
    for (const char* v : {"v1", "v2", "v3"}) CHECK(h.observe(v, "Drag")); // consecutive frames: one step
    CHECK(h.depth() == 1u);
    CHECK_FALSE(h.observe("v3", "idle")); // a quiet frame ends the step
    CHECK(h.observe("v4", "Toggle"));
    CHECK(h.depth() == 2u);
    CHECK(h.undo_label() == "Toggle");

    CHECK(h.undo() == std::optional<std::string>("v3"));
    CHECK_FALSE(h.observe("v3", "after undo")); // applying the undone state records nothing
    CHECK(h.undo() == std::optional<std::string>("v0")); // the whole drag undoes at once
    CHECK_FALSE(h.undo().has_value());
    CHECK(h.redo() == std::optional<std::string>("v3"));
    CHECK(h.can_redo());

    CHECK(h.observe("v9", "Branch")); // new edit after undo drops the redo branch
    CHECK_FALSE(h.can_redo());
    CHECK(h.undo() == std::optional<std::string>("v3"));
}

TEST_CASE("editor.snapshot_history: depth is bounded and reset starts a new document") {
    SnapshotHistory h(3);
    h.reset("0");
    for (int i = 1; i <= 6; ++i) {
        CHECK(h.observe(std::to_string(i), "edit"));
        CHECK_FALSE(h.observe(std::to_string(i), "idle"));
    }
    CHECK(h.depth() == 3u);
    CHECK(h.undo() == std::optional<std::string>("5"));
    CHECK(h.undo() == std::optional<std::string>("4"));
    CHECK(h.undo() == std::optional<std::string>("3"));
    CHECK_FALSE(h.undo().has_value()); // older steps were trimmed
    h.reset("doc2");
    CHECK_FALSE(h.can_undo());
    CHECK_FALSE(h.can_redo());
}

TEST_CASE("editor.guid_remap: references follow their entity or become -1") {
    const std::vector<nova::u64> before{11, 22, 33, 44, 55};
    // Delete index 1 (guid 22) and reorder the tail.
    const std::vector<nova::u64> after{11, 55, 33, 44};
    const GuidIndex now(after);
    CHECK(remap_index(0, before, now) == 0);
    CHECK(remap_index(1, before, now) == -1); // deleted
    CHECK(remap_index(2, before, now) == 2);
    CHECK(remap_index(4, before, now) == 1);  // moved
    CHECK(remap_index(-1, before, now) == -1);
    CHECK(remap_index(99, before, now) == -1);
    const std::vector<nova::u64> zeros{0, 0};
    CHECK(GuidIndex(zeros).index_of(0) == -1); // guid 0 never matches
}

// ---- Phase 5: sticky per-field prefab overrides ---------------------------------------------------------

namespace {
struct OvItem {
    float hp = 100.0f;
    bool locked = false;
    std::string prompt = "Open";
};
constexpr nova::editor::OverrideField<OvItem> kOvFields[] = {
    {"hp", "Health", [](const OvItem& a, const OvItem& b) { return std::abs(a.hp - b.hp) <= 0.006f; },
     [](OvItem& d, const OvItem& s) { d.hp = s.hp; }},
    {"locked", "Locked", [](const OvItem& a, const OvItem& b) { return a.locked == b.locked; },
     [](OvItem& d, const OvItem& s) { d.locked = s.locked; }},
    {"prompt", "Prompt", [](const OvItem& a, const OvItem& b) { return a.prompt == b.prompt; },
     [](OvItem& d, const OvItem& s) { d.prompt = s.prompt; }},
};
constexpr std::span<const nova::editor::OverrideField<OvItem>> kOv{kOvFields};
} // namespace

TEST_CASE("NOVA Overrides: prefab changes reach only fields the instance did not override") {
    using namespace nova::editor;
    OvItem prefab{};
    OvItem inst = prefab;
    inst.hp = 50.0f;
    OverrideMask m = detect_overrides(kOv, inst, prefab, 0);
    CHECK(override_count(m) == 1u);

    OvItem next = prefab;
    next.hp = 200.0f;
    next.prompt = "Breach";
    CHECK(merge_from_prefab(kOv, inst, next, m) == 1u);
    CHECK(inst.hp == doctest::Approx(50.0f));
    CHECK(inst.prompt == "Breach");
    CHECK_FALSE(inst.locked);
}

TEST_CASE("NOVA Overrides: sticky until reverted, even when the value matches the prefab again") {
    using namespace nova::editor;
    OvItem prefab{};
    OvItem inst = prefab;
    inst.locked = true;
    OverrideMask m = detect_overrides(kOv, inst, prefab, 0);
    inst.locked = false; // designer sets it back by hand: still an explicit choice
    m = detect_overrides(kOv, inst, prefab, m);
    REQUIRE(override_count(m) == 1u);

    OvItem next = prefab;
    next.locked = true;
    (void)merge_from_prefab(kOv, inst, next, m);
    CHECK_FALSE(inst.locked); // explicit override survives the prefab change

    revert_override(kOv, inst, next, m, 1);
    CHECK(inst.locked);
    CHECK(m == 0u);
    revert_override(kOv, inst, next, m, 99); // out of range: no-op
    CHECK(m == 0u);
}

TEST_CASE("NOVA Overrides: key list round trip tolerates unknown and empty keys") {
    using namespace nova::editor;
    const OverrideMask m = override_bit(0) | override_bit(2);
    const std::string keys = override_mask_to_keys(kOv, m);
    CHECK(keys == "hp,prompt");
    CHECK(override_keys_to_mask(kOv, keys) == m);
    CHECK(override_keys_to_mask(kOv, "") == 0u);
    CHECK(override_keys_to_mask(kOv, "gone_field,locked,,hp") == (override_bit(0) | override_bit(1)));
    CHECK(override_mask_to_keys(kOv, 0).empty());
}
