#pragma once

// Editor command system: every editor operation is an EditorCommand with
// do/undo/redo, held by a bounded CommandStack. Continuous edits (slider
// drags, gizmo moves) coalesce into one stack entry via command merging.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace nova::editor {

class EditorCommand {
public:
    virtual ~EditorCommand() = default;

    virtual void undo() = 0;
    virtual void redo() = 0;

    [[nodiscard]] virtual auto name() const -> std::string = 0;

    // Absorb a follow-up command into this one (return true when absorbed).
    // Used to collapse a continuous edit into a single undo step.
    [[nodiscard]] virtual auto try_merge(EditorCommand& next) -> bool = 0;
};

// Sequence-of-snapshots or lambda-backed command; the workhorse for scene ops.
class LambdaCommand final : public EditorCommand {
public:
    using Action = std::function<void()>;

    LambdaCommand(std::string name, Action undo_fn, Action redo_fn)
        : name_(std::move(name)), undo_fn_(std::move(undo_fn)), redo_fn_(std::move(redo_fn)) {}

    void undo() override { undo_fn_(); }
    void redo() override { redo_fn_(); }
    [[nodiscard]] auto name() const -> std::string override { return name_; }
    [[nodiscard]] auto try_merge(EditorCommand&) -> bool override { return false; }

private:
    std::string name_;
    Action undo_fn_;
    Action redo_fn_;
};

// Generic "value changed" command. Commands sharing a non-zero tag merge, so a
// drag produces one undo step whose redo applies the newest value.
template <typename T>
class PropertyCommand final : public EditorCommand {
public:
    using Setter = std::function<void(const T&)>;

    PropertyCommand(std::string name, T old_value, T new_value, Setter setter, std::uint64_t tag = 0)
        : name_(std::move(name)), old_(std::move(old_value)), new_(std::move(new_value)),
          setter_(std::move(setter)), tag_(tag) {}

    void undo() override { setter_(old_); }
    void redo() override { setter_(new_); }
    [[nodiscard]] auto name() const -> std::string override { return name_; }

    [[nodiscard]] auto try_merge(EditorCommand& next) -> bool override {
        auto* other = dynamic_cast<PropertyCommand*>(&next);
        if (other == nullptr || tag_ == 0 || other->tag_ != tag_) return false;
        new_ = std::move(other->new_);
        return true;
    }

    [[nodiscard]] auto value() const -> const T& { return new_; }

private:
    std::string name_;
    T old_;
    T new_;
    Setter setter_;
    std::uint64_t tag_;
};

class CommandStack final {
public:
    using depth_type = std::size_t;

    explicit CommandStack(depth_type max_depth = 64) : max_depth_(max_depth) {}

    CommandStack(const CommandStack&) = delete;
    CommandStack& operator=(const CommandStack&) = delete;
    CommandStack(CommandStack&&) = default;
    CommandStack& operator=(CommandStack&&) = default;

    // Execute: runs redo() on the command, so commands are the single source of
    // truth — callers mutate first, then hand in a command that re-applies the
    // same state (redo() implementations should be idempotent re-applications).
    void execute(std::unique_ptr<EditorCommand> cmd) {
        if (!cmd) return;
        redo_.clear();
        if (!undo_.empty() && undo_.back()->try_merge(*cmd)) return;
        cmd->redo();
        undo_.push_back(std::move(cmd));
        if (undo_.size() > max_depth_) undo_.erase(undo_.begin());
    }

    [[nodiscard]] auto can_undo() const -> bool { return !undo_.empty(); }
    [[nodiscard]] auto can_redo() const -> bool { return !redo_.empty(); }

    [[nodiscard]] auto undo_name() const -> std::string { return undo_.empty() ? "" : undo_.back()->name(); }
    [[nodiscard]] auto redo_name() const -> std::string { return redo_.empty() ? "" : redo_.back()->name(); }

    auto undo() -> bool {
        if (undo_.empty()) return false;
        auto cmd = std::move(undo_.back());
        undo_.pop_back();
        cmd->undo();
        redo_.push_back(std::move(cmd));
        return true;
    }

    auto redo() -> bool {
        if (redo_.empty()) return false;
        auto cmd = std::move(redo_.back());
        redo_.pop_back();
        cmd->redo();
        undo_.push_back(std::move(cmd));
        if (undo_.size() > max_depth_) undo_.erase(undo_.begin());
        return true;
    }

    void clear();

    [[nodiscard]] auto depth() const -> depth_type { return undo_.size(); }
    [[nodiscard]] auto max_depth() const -> depth_type { return max_depth_; }

private:
    std::vector<std::unique_ptr<EditorCommand>> undo_;
    std::vector<std::unique_ptr<EditorCommand>> redo_;
    depth_type max_depth_;
};

} // namespace nova::editor
