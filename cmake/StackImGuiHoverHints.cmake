# Honor the desktop context's hint setting before ImGui allocates a popup or submits its contents.
set(STACK_IMGUI_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/imgui_stack.cpp")
set(imgui_core_source "${imgui_SOURCE_DIR}/imgui.cpp")
file(READ "${imgui_core_source}" imgui_content)
set(tooltip_anchor "const bool is_dragdrop_tooltip = g.DragDropWithinSource || g.DragDropWithinTarget;")
string(FIND "${imgui_content}" "${tooltip_anchor}" tooltip_anchor_offset)
if(tooltip_anchor_offset EQUAL -1)
    message(FATAL_ERROR "Pinned ImGui tooltip entry point changed")
endif()
string(REPLACE "${tooltip_anchor}" "${tooltip_anchor}
    if (!is_dragdrop_tooltip && (g.IO.ConfigFlags & Stack::Ui::NoHoverHints))
    {
        g.NextWindowData.ClearFlags();
        return false;
    }" imgui_content "${imgui_content}")
string(REPLACE "\n#include \"imgui_internal.h\"\n" "\n#include \"imgui_internal.h\"\n#include \"Utils/HoverHints.h\"\n"
    imgui_content "${imgui_content}")
file(CONFIGURE OUTPUT "${STACK_IMGUI_SOURCE}" CONTENT "${imgui_content}" @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${imgui_core_source}")
