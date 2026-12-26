cmake_minimum_required(VERSION 3.21)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS manifest.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" manifest)
string(JSON cam_version GET "${manifest}" version)
project(omarchy-cam VERSION ${cam_version} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omarchy-cam_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omarchy-cam_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omarchy-cam_core STATIC ${omarchy-cam_sources})
target_include_directories(omarchy-cam_core PUBLIC src)
target_link_libraries(omarchy-cam_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_definitions(omarchy-cam_core PUBLIC CAM_VERSION="${PROJECT_VERSION}")
target_compile_options(omarchy-cam_core PUBLIC -Wall -Wextra)

add_executable(omarchy-cam src/main.cpp src/resources.qrc)
target_link_libraries(omarchy-cam PRIVATE omarchy-cam_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omarchy-cam_tests tests/omarchy-cam_tests.cpp src/resources.qrc)
target_link_libraries(omarchy-cam_tests PRIVATE omarchy-cam_core Qt6::Test)
add_test(NAME omarchy-cam_tests COMMAND omarchy-cam_tests)
set_tests_properties(omarchy-cam_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omarchy-cam RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omarchy-cam.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omarchy-cam.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omarchy-cam)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
target_link_libraries(omarchy-cam_core PUBLIC PkgConfig::MPV)
install(FILES share/machines DESTINATION ${CMAKE_INSTALL_DATADIR}/omarchy-cam)
set(widget_dir ${CMAKE_INSTALL_DATADIR}/omarchy-cam/alex.cam)
install(FILES manifest.json BarWidget.qml DESTINATION ${widget_dir})
install(DIRECTORY i18n DESTINATION ${widget_dir})
configure_file(share/machines machines COPYONLY)
add_test(NAME protocol COMMAND python3 ${CMAKE_SOURCE_DIR}/tests/integration.py $<TARGET_FILE:omarchy-cam>)
set_tests_properties(protocol PROPERTIES TIMEOUT 40)
