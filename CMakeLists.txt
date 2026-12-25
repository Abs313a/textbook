cmake_minimum_required(VERSION 3.21)
project(textbook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 DBus Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB textbook_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM textbook_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(textbook_core STATIC ${textbook_sources})
target_include_directories(textbook_core PUBLIC src)
target_link_libraries(textbook_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(textbook_core PUBLIC -Wall -Wextra)

# The version comes from the release, never from the code: a tag's tarball
# unpacks as textbook-<version>, and a checkout asks git.
get_filename_component(source_dir_name "${CMAKE_CURRENT_SOURCE_DIR}" NAME)
if(source_dir_name MATCHES "^textbook-([0-9][0-9.]*)$")
  set(TEXTBOOK_VERSION "${CMAKE_MATCH_1}")
else()
  execute_process(COMMAND git describe --tags --always --dirty
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE TEXTBOOK_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  string(REGEX REPLACE "^v" "" TEXTBOOK_VERSION "${TEXTBOOK_VERSION}")
  if(NOT TEXTBOOK_VERSION)
    set(TEXTBOOK_VERSION dev)
  endif()
endif()

add_executable(textbook src/main.cpp src/resources.qrc)
target_link_libraries(textbook PRIVATE textbook_core)
target_compile_definitions(textbook PRIVATE TEXTBOOK_VERSION="${TEXTBOOK_VERSION}")

# The launcher entry and the icon are named after the app: the entry's
# StartupWMClass and the window's icon name rely on it.
include(GNUInstallDirs)
install(TARGETS textbook RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/textbook.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/textbook.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/textbook)

enable_testing()
add_executable(textbook_tests tests/textbook_tests.cpp)
target_link_libraries(textbook_tests PRIVATE textbook_core Qt6::Test)
add_test(NAME textbook_tests COMMAND textbook_tests)
set_tests_properties(textbook_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# --help and --version answer without a display, as on a TTY or over SSH.
add_test(NAME textbook_version_without_display
  COMMAND ${CMAKE_COMMAND} -E env --unset=QT_QPA_PLATFORM --unset=WAYLAND_DISPLAY --unset=DISPLAY
          $<TARGET_FILE:textbook> --version)
# A checkout without tags reports git's commit or "dev" rather than a number.
set_tests_properties(textbook_version_without_display PROPERTIES PASS_REGULAR_EXPRESSION "^textbook [0-9a-z]")
