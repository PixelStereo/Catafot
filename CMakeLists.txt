cmake_minimum_required(VERSION 3.21)
include(cmake/Version.cmake)
project(Synop VERSION ${SYNOP_VERSION_NUMERIC} LANGUAGES CXX)
# What the packaging scripts read, so that they never rebuild the name
file(WRITE "${CMAKE_BINARY_DIR}/application.json"
     "{\"name\":\"${SYNOP_APP_NAME}\",\"version\":\"${SYNOP_VERSION}\"}\n")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Multimedia)
set(PXS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PXS_CORE_BUILD_RTMIDI ON CACHE BOOL "" FORCE) # the MIDI ports (CoreMIDI, WinMM, ALSA)
add_subdirectory(third_party/pxs-qt EXCLUDE_FROM_ALL)

# The device manager, with nothing of Synop: what a host needs (its devices, its DMX sender) it gives. In two libraries, so that one without
# audio needs neither Qt Multimedia nor miniaudio
add_library(devicemanager STATIC src/devicemanager/Ports.cpp src/devicemanager/History.cpp src/devicemanager/Router.cpp
  src/devicemanager/Connections.cpp src/devicemanager/ListPage.cpp src/devicemanager/Pages.cpp
  src/devicemanager/OscQueryView.cpp src/devicemanager/Manager.cpp src/devicemanager/DmxPage.cpp src/devicemanager/DmxOutputs.cpp src/devicemanager/DmxInputs.cpp)
set_target_properties(devicemanager PROPERTIES AUTOMOC ON)
target_include_directories(devicemanager PUBLIC src/devicemanager)
target_link_libraries(devicemanager PUBLIC pxs::devices pxs::oscclient pxs::remoteview pxs::midi pxs::controls pxs::dmxout pxs::dmxoutview pxs::dmxnet pxs::dmxview pxs::theme pxs::widgets Qt6::Widgets Qt6::Network)

# miniaudio (single header): the audio outputs of the LTC, with their channels
add_library(devicemanager_media STATIC src/devicemanager/media/Timecodes.cpp src/devicemanager/media/MediaPages.cpp src/devicemanager/media/Miniaudio.cpp)
set_target_properties(devicemanager_media PROPERTIES AUTOMOC ON)
target_include_directories(devicemanager_media PUBLIC src/devicemanager/media PRIVATE third_party/miniaudio)
target_link_libraries(devicemanager_media PUBLIC devicemanager pxs::timecode Qt6::Multimedia PRIVATE ${CMAKE_DL_LIBS})

# The Log panel of NyxMap (the events of OSC and MIDI, merged when repeated, shown ten times a second at most)
# The icon: the .icns in the bundle's Resources, the .ico in the Windows executable
set(SYNOP_ICON packaging/synop.icns)
set_source_files_properties(${SYNOP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
if(WIN32)
  configure_file(packaging/synop.rc.in "${CMAKE_BINARY_DIR}/synop.rc" @ONLY)
  set(SYNOP_ICON "${CMAKE_BINARY_DIR}/synop.rc")
endif()
add_executable(Synop WIN32 MACOSX_BUNDLE ${SYNOP_ICON} src/main.cpp src/log/EventLog.cpp src/log/LogModel.cpp src/log/LogPanel.cpp)
set_target_properties(Synop PROPERTIES AUTOMOC ON)
target_include_directories(Synop PRIVATE src src/log)
target_link_libraries(Synop PRIVATE devicemanager_media pxs::timelineview)
target_compile_definitions(Synop PRIVATE SYNOP_NAME="${SYNOP_APP_NAME}")
# Info.plist: macOS asks the user before an application listens to an audio input (LTC, the level of a device)
set_target_properties(Synop PROPERTIES OUTPUT_NAME "${SYNOP_APP_NAME}"
  MACOSX_BUNDLE_GUI_IDENTIFIER com.pixelstereo.synop
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in")
if(APPLE AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
  # Seal Info.plist and give the local app its bundle identity before macOS asks for consent.
  add_custom_command(TARGET Synop POST_BUILD
    COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_DIR:Synop>" VERBATIM)
endif()

# The Device Manager driven offscreen: cmake -DSYNOP_BUILD_TESTS=ON, then ctest (QT_QPA_PLATFORM=offscreen is set for it)
option(SYNOP_BUILD_TESTS "Build the tests" OFF)
if(SYNOP_BUILD_TESTS)
  enable_testing()
  add_executable(synop_manager_test test/manager_test.cpp src/log/EventLog.cpp src/log/LogModel.cpp src/log/LogPanel.cpp)
  set_target_properties(synop_manager_test PROPERTIES AUTOMOC ON)
  target_include_directories(synop_manager_test PRIVATE src src/log)
  target_link_libraries(synop_manager_test PRIVATE devicemanager_media pxs::timelineview)
  add_executable(synop_devicemanager_test test/devicemanager_test.cpp)
  target_link_libraries(synop_devicemanager_test PRIVATE devicemanager_media pxs::oscclient pxs::tree)
  add_test(NAME devicemanager COMMAND synop_devicemanager_test)
  set_tests_properties(devicemanager PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  add_executable(synop_project_test test/project_test.cpp)
  target_include_directories(synop_project_test PRIVATE src)
  target_link_libraries(synop_project_test PRIVATE Qt6::Core)
  add_test(NAME project COMMAND synop_project_test)
  add_test(NAME manager COMMAND synop_manager_test)
  set_tests_properties(manager PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
