cmake_minimum_required(VERSION 3.21)
include(cmake/Version.cmake)
project(Catafot VERSION ${CATAFOT_VERSION_NUMERIC} LANGUAGES CXX)
# What the packaging scripts read, so that they never rebuild the name
file(WRITE "${CMAKE_BINARY_DIR}/application.json"
     "{\"name\":\"${CATAFOT_APP_NAME}\",\"version\":\"${CATAFOT_VERSION}\"}\n")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Multimedia)
set(PXS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PXS_CORE_BUILD_RTMIDI ON CACHE BOOL "" FORCE) # the MIDI ports (CoreMIDI, WinMM, ALSA)
add_subdirectory(third_party/pxs-qt EXCLUDE_FROM_ALL)

# The Log panel of NyxMap (the events of OSC and MIDI, merged when repeated, shown ten times a second at most)
# The icon: the .icns in the bundle's Resources, the .ico in the Windows executable
set(CATAFOT_ICON packaging/catafot.icns)
set_source_files_properties(${CATAFOT_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
if(WIN32)
  configure_file(packaging/catafot.rc.in "${CMAKE_BINARY_DIR}/catafot.rc" @ONLY)
  set(CATAFOT_ICON "${CMAKE_BINARY_DIR}/catafot.rc")
endif()
add_executable(Catafot WIN32 MACOSX_BUNDLE ${CATAFOT_ICON} src/main.cpp src/Miniaudio.cpp src/log/EventLog.cpp src/log/LogModel.cpp src/log/LogPanel.cpp)
set_target_properties(Catafot PROPERTIES AUTOMOC ON)
# miniaudio (single header): the audio outputs of the LTC, with their channels
target_include_directories(Catafot PRIVATE src/log third_party/miniaudio)
target_link_libraries(Catafot PRIVATE ${CMAKE_DL_LIBS})
target_link_libraries(Catafot PRIVATE pxs::devices pxs::oscclient pxs::midi pxs::dmxout pxs::dmxoutview pxs::dmxnet pxs::dmxview pxs::timecode pxs::theme pxs::widgets Qt6::Widgets Qt6::Multimedia)
target_compile_definitions(Catafot PRIVATE CATAFOT_NAME="${CATAFOT_APP_NAME}")
# Info.plist: macOS asks the user before an application listens to an audio input (LTC, the level of a device)
set_target_properties(Catafot PROPERTIES OUTPUT_NAME "${CATAFOT_APP_NAME}"
  MACOSX_BUNDLE_GUI_IDENTIFIER com.pixelstereo.catafot
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in")
if(APPLE AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
  # Seal Info.plist and give the local app its bundle identity before macOS asks for consent.
  add_custom_command(TARGET Catafot POST_BUILD
    COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:Catafot>" VERBATIM)
endif()

# The Device Manager driven offscreen: cmake -DCATAFOT_BUILD_TESTS=ON, then ctest (QT_QPA_PLATFORM=offscreen is set for it)
option(CATAFOT_BUILD_TESTS "Build the tests" OFF)
if(CATAFOT_BUILD_TESTS)
  enable_testing()
  add_executable(catafot_manager_test test/manager_test.cpp src/Miniaudio.cpp src/log/EventLog.cpp src/log/LogModel.cpp src/log/LogPanel.cpp)
  set_target_properties(catafot_manager_test PROPERTIES AUTOMOC ON)
  target_include_directories(catafot_manager_test PRIVATE src src/log third_party/miniaudio)
  target_link_libraries(catafot_manager_test PRIVATE ${CMAKE_DL_LIBS} pxs::devices pxs::oscclient pxs::midi pxs::dmxout pxs::dmxoutview pxs::dmxnet pxs::dmxview pxs::timecode pxs::theme pxs::widgets Qt6::Widgets Qt6::Multimedia)
  add_executable(catafot_project_test test/project_test.cpp)
  target_include_directories(catafot_project_test PRIVATE src)
  target_link_libraries(catafot_project_test PRIVATE Qt6::Core)
  add_test(NAME project COMMAND catafot_project_test)
  add_test(NAME manager COMMAND catafot_manager_test)
  set_tests_properties(manager PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
