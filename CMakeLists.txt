cmake_minimum_required(VERSION 3.21)
project(ClassicCpp VERSION 1.0.0 LANGUAGES C CXX)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.12)
pkg_check_modules(VTE4 IMPORTED_TARGET vte-2.91-gtk4)
pkg_check_modules(GTK4_X11 IMPORTED_TARGET gtk4-x11 x11)

find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
file(GLOB TEMPLATE_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/templates/*")
file(GLOB_RECURSE IDE_ASSETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/*.png")
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/project-template-resources.c"
    COMMAND "${GLIB_COMPILE_RESOURCES}" --generate-source
        --sourcedir "${CMAKE_CURRENT_SOURCE_DIR}/templates"
        --sourcedir "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        --target "${CMAKE_CURRENT_BINARY_DIR}/project-template-resources.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/templates/resources.xml"
    DEPENDS ${TEMPLATE_FILES} ${IDE_ASSETS}
    VERBATIM
)

add_executable(classic-cpp
    src/main.cpp src/window.cpp src/window.h src/editor.cpp src/editor.h
    src/completion.cpp src/completion.h src/editor_completion.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/project-template-resources.c"
    src/project_templates.cpp src/workspace.cpp src/project_search.cpp src/git_panel.cpp src/workflow.cpp src/widgets.cpp src/widgets.h src/splash.cpp src/splash.h src/formatting.cpp src/appearance.cpp src/icons.cpp src/icons.h src/project_state.cpp src/window_placement.cpp src/window_placement.h
    src/terminal.cpp src/terminal.h src/build.cpp src/build.h src/debugger.cpp src/debugger.h
    src/form_model.cpp src/form_model.h src/form_designer.cpp src/form_designer.h src/window_forms.cpp
)
set_target_properties(classic-cpp PROPERTIES AUTOMOC ON CXX_EXTENSIONS OFF)
target_compile_features(classic-cpp PRIVATE cxx_std_20)
target_compile_definitions(classic-cpp PRIVATE QT_NO_KEYWORDS)
target_compile_options(classic-cpp PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>)
target_link_libraries(classic-cpp PRIVATE Qt6::Core PkgConfig::GTK4 util)
if(GTK4_X11_FOUND)
    target_link_libraries(classic-cpp PRIVATE PkgConfig::GTK4_X11)
    target_compile_definitions(classic-cpp PRIVATE CLASSIC_X11)
endif()
if(VTE4_FOUND)
    target_link_libraries(classic-cpp PRIVATE PkgConfig::VTE4)
    target_compile_definitions(classic-cpp PRIVATE CLASSIC_VTE4)
endif()
install(TARGETS classic-cpp RUNTIME DESTINATION bin)
install(FILES assets/crystal/NOTICE.txt assets/crystal/COPYING.LIB DESTINATION share/doc/classic-cpp/crystalsvg)
install(FILES assets/org.classiccpp.Workbench.desktop DESTINATION share/applications)
install(FILES assets/workbench-icon.png DESTINATION share/icons/hicolor/512x512/apps
    RENAME org.classiccpp.Workbench.png)
