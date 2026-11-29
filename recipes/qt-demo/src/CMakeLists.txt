cmake_minimum_required(VERSION 3.22)
project(qt-demo LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS Widgets WaylandClient)
qt_standard_project_setup()

qt_add_executable(qt-demo main.cpp)
target_link_libraries(qt-demo PRIVATE Qt6::Widgets)

# Qt is static here: platform plugins are linked into the program.
qt_import_plugins(qt-demo
	INCLUDE Qt6::QWaylandIntegrationPlugin Qt6::QWaylandXdgShellIntegrationPlugin
	        Qt6::QWaylandBradientDecorationPlugin Qt6::QLinuxFbIntegrationPlugin)

install(TARGETS qt-demo RUNTIME DESTINATION bin)
