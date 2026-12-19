add_library(
  editor OBJECT
  UndoStack.h
  UndoStack.cpp
  EditorCamera.h
  EditorCamera.cpp
  ViewportPicker.h
  ViewportPicker.cpp
  TransformGizmo.h
  TransformGizmo.cpp
  ComponentInspector.h
  ComponentInspector.cpp
  HierarchyPanel.h
  HierarchyPanel.cpp
  InspectorPanel.h
  InspectorPanel.cpp
  EditorToolbar.h
  EditorToolbar.cpp
  LevelEditor.h
  LevelEditor.cpp
  FoliageBrush.h
  FoliageBrush.cpp)

target_link_libraries(editor PRIVATE glm)
set_target_properties(editor PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(MSVC)
    set_target_properties(editor PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
