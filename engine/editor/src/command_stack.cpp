#include "nova/editor/commands.hpp"

namespace nova::editor {

void CommandStack::clear() {
    undo_.clear();
    redo_.clear();
}

} // namespace nova::editor
