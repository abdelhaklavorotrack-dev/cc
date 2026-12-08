#include "nova/editor/asset_vfs.hpp"
#include "nova/editor/log_buffer.hpp"
#include "nova/editor/thumbnail_lru.hpp"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

std::filesystem::path make_temp_vfs_root(const char* tag) {
    const auto ts = std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir = std::filesystem::temp_directory_path() /
               ("nova_vfs_test_" + std::string(tag) + "_" + std::to_string(ts));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

} // namespace

TEST_CASE("editor.asset_vfs: scaffolding, indexing, search, rename & move preserve GUIDs") {
    const auto root = make_temp_vfs_root("ops");
    const auto assets_dir = root / "Assets";

    nova::editor::AssetVfs vfs;
    vfs.set_root(assets_dir, "Assets", true, false);

    auto snap = vfs.snapshot();
    REQUIRE(snap != nullptr);
    CHECK(snap->folders.size() >= 9u); // Assets + 8 default folders

    // Create nested folder + auto-deduplicate duplicate names
    const std::string f1 = vfs.create_folder("Environment", "Rocks");
    CHECK(f1 == "Environment/Rocks");
    const std::string f2 = vfs.create_folder("Environment", "Rocks");
    CHECK(f2 == "Environment/Rocks (2)");

    // Create a material asset and verify GUID stability across rename and move
    const std::string mat_rel = vfs.create_material_asset("Materials", "Granite");
    REQUIRE(!mat_rel.empty());
    const nova::u64 guid_before = vfs.guid_for_path(mat_rel);
    CHECK(guid_before != 0ull);
    CHECK(vfs.path_for_guid(guid_before) == mat_rel);

    std::string renamed_rel;
    CHECK(vfs.rename_entry(mat_rel, "Basalt.nova.mat.json", &renamed_rel));
    CHECK(renamed_rel == "Materials/Basalt.nova.mat.json");
    CHECK(vfs.guid_for_path(renamed_rel) == guid_before);
    CHECK(vfs.path_for_guid(guid_before) == renamed_rel);

    std::string moved_rel;
    CHECK(vfs.move_entry(renamed_rel, "Environment/Rocks", &moved_rel));
    CHECK(moved_rel == "Environment/Rocks/Basalt.nova.mat.json");
    CHECK(vfs.guid_for_path(moved_rel) == guid_before);

    // Search recursively across folders
    snap = vfs.snapshot();
    const auto hits = snap->search("basalt", "", true);
    REQUIRE(hits.size() == 1u);
    CHECK(hits[0]->type == nova::editor::AssetType::Material);
    CHECK(hits[0]->guid == guid_before);

    // Prevent moving a folder into itself
    CHECK_FALSE(vfs.move_entry("Environment", "Environment/Rocks"));

    // Duplicate + Delete cleanly (non-recycle for temp dir)
    const std::string dup_rel = vfs.duplicate_entry(moved_rel);
    CHECK(!dup_rel.empty());
    CHECK(vfs.delete_entry(dup_rel, false));
    CHECK(vfs.guid_for_path(dup_rel) == 0ull);

    // Path confinement security: reject traversal outside root
    CHECK_FALSE(vfs.is_inside_root(assets_dir / ".." / "outside.txt"));
    CHECK(vfs.is_inside_root(assets_dir / "Models" / "hero.glb"));
    CHECK(nova::editor::AssetVfs::sanitize_filename("..bad/name:*?<>|") == "badname");

    vfs.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

TEST_CASE("editor.thumbnail_lru: bounded capacity evicts least-recently-used keys") {
    nova::editor::ThumbnailLruTracker lru(3);
    CHECK(lru.touch_or_insert(10).empty());
    CHECK(lru.touch_or_insert(20).empty());
    CHECK(lru.touch_or_insert(30).empty());
    CHECK(lru.size() == 3u);

    // Touch 10 -> order becomes [10, 30, 20], so 20 is now LRU
    CHECK(lru.touch_or_insert(10).empty());
    const auto ev = lru.touch_or_insert(40);
    REQUIRE(ev.size() == 1u);
    CHECK(ev[0] == 20u);
    CHECK_FALSE(lru.contains(20u));
    CHECK(lru.contains(10u));
    CHECK(lru.contains(30u));
    CHECK(lru.contains(40u));
}

TEST_CASE("editor.log_buffer: live sink capture, error/warn counters & filtering") {
    nova::editor::EditorLogBuffer buf(64);
    buf.attach();
    NOVA_INFO("TestCh", "hello studio info");
    NOVA_WARN("TestCh", "shader cache warning");
    NOVA_ERROR("TestCh", "missing texture file");
    buf.detach();

    CHECK(buf.size() >= 3u);
    CHECK(buf.warn_count() >= 1u);
    CHECK(buf.error_count() >= 1u);

    std::vector<nova::editor::LogEntry> out;
    buf.copy_filtered(out, 3, "missing");
    REQUIRE(out.size() == 1u);
    CHECK(out[0].channel == "TestCh");
    buf.clear();
    CHECK(buf.size() == 0u);
    CHECK(buf.error_count() == 0u);
}

TEST_CASE("editor.asset_vfs: smart 3D model import packages Model, Textures & .nova.mat.json") {
    const auto tmp = std::filesystem::temp_directory_path() / "nova_smart_model_pkg_test";
    const auto src_dir = tmp / "external_src";
    const auto root_dir = tmp / "project_assets";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(src_dir, ec);
    std::filesystem::create_directories(root_dir, ec);

    // Create a mock external 3D model + sibling Albedo & Normal textures + Arabic/Unicode siblings (must NEVER crash!)
    const auto glb_path = src_dir / "Colt1911.glb";
    const auto alb_path = src_dir / "Colt1911_albedo.png";
    const auto nrm_path = src_dir / "Colt1911_normal.png";
    const auto arabic_sib = src_dir / std::filesystem::path(u8"17761841145eي0c.png");
    const auto emdash_sib = src_dir / std::filesystem::path(u8"city — v2.zip");
    { std::ofstream f(glb_path, std::ios::binary); f << "glTF"; }
    { std::ofstream f(alb_path, std::ios::binary); f << "PNG_ALB"; }
    { std::ofstream f(nrm_path, std::ios::binary); f << "PNG_NRM"; }
    { std::ofstream f(arabic_sib, std::ios::binary); f << "ARABIC"; }
    { std::ofstream f(emdash_sib, std::ios::binary); f << "EMDASH"; }

    nova::editor::AssetVfs vfs;
    vfs.set_root(root_dir, "Assets", true, false);
    const std::array<std::filesystem::path, 1> files = {glb_path};
    const auto imported = vfs.import_files_into("", files, true);
    REQUIRE(imported.size() == 1u);

    const auto pkg_root = root_dir / "Models" / "Colt1911";
    CHECK(std::filesystem::exists(pkg_root / "Model" / "Colt1911.glb"));
    CHECK(std::filesystem::exists(pkg_root / "Textures" / "Colt1911_albedo.png"));
    CHECK(std::filesystem::exists(pkg_root / "Textures" / "Colt1911_normal.png"));
    const auto mat_file = pkg_root / "Materials" / "Colt1911.nova.mat.json";
    CHECK(std::filesystem::exists(mat_file));

    // Verify smart material config JSON links both model and auto-detected textures
    std::ifstream mf(mat_file, std::ios::binary);
    const std::string mat_txt((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    CHECK(mat_txt.find("Models/Colt1911/Model/Colt1911.glb") != std::string::npos);
    CHECK(mat_txt.find("Colt1911_albedo.png") != std::string::npos);
    CHECK(mat_txt.find("Colt1911_normal.png") != std::string::npos);

    vfs.shutdown();
    std::filesystem::remove_all(tmp, ec);
}

// "editor.preview" (needs the renderer) lives in thumbnail_preview_tests.cpp, built with NOVA_WITH_VULKAN.
