cmake_minimum_required(VERSION 3.21)
include(cmake/Version.cmake)
project(Synop VERSION ${SYNOP_VERSION_NUMERIC} LANGUAGES CXX)
# What the packaging scripts read, so that they never rebuild the name
file(WRITE "${CMAKE_BINARY_DIR}/application.json"
     "{\"name\":\"${SYNOP_APP_NAME}\",\"version\":\"${SYNOP_VERSION}\"}\n")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Multimedia)

# pxs-qt uses the NDI and OMT targets supplied by the application.
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/pxs-av/CMakeLists.txt")
  message(FATAL_ERROR "pxs-av is missing: run git submodule update --init --recursive")
endif()
set(PXS_AV_AUDIO OFF CACHE BOOL "")
set(PXS_AV_SYPHON OFF CACHE BOOL "")
set(PXS_AV_SPOUT OFF CACHE BOOL "")
add_subdirectory(third_party/pxs-av EXCLUDE_FROM_ALL)

set(PXS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PXS_CORE_BUILD_RTMIDI ON CACHE BOOL "" FORCE) # the MIDI ports (CoreMIDI, WinMM, ALSA)
add_subdirectory(third_party/pxs-qt EXCLUDE_FROM_ALL)
if(NOT TARGET pxs::atc)
  message(FATAL_ERROR "ATC over NDI and OMT requires both PXS_AV_NDI and PXS_AV_OMT and a recursive submodule checkout")
endif()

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
target_link_libraries(Synop PRIVATE pxs::devicemanager_media pxs::atc pxs::timelineview)
target_compile_definitions(Synop PRIVATE SYNOP_NAME="${SYNOP_APP_NAME}")
# Info.plist: macOS asks the user before an application listens to an audio input (LTC, the level of a device)
set_target_properties(Synop PROPERTIES OUTPUT_NAME "${SYNOP_APP_NAME}"
  MACOSX_BUNDLE_GUI_IDENTIFIER com.pixelstereo.synop
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist.in")
# The NDI library (ATC over NDI), put in the bundle when this machine has one: it is loaded at run time, never linked
if(APPLE)
  find_file(SYNOP_NDI_LIBRARY libndi.dylib PATHS ENV NDI_RUNTIME_DIR_V6 /usr/local/lib "/Library/NDI SDK for Apple/lib/macOS"
            NO_DEFAULT_PATH DOC "libndi.dylib to put in the application")
  if(SYNOP_NDI_LIBRARY)
    add_custom_command(TARGET Synop POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SYNOP_NDI_LIBRARY}" "$<TARGET_BUNDLE_CONTENT_DIR:Synop>/Frameworks/libndi.dylib" VERBATIM)
  else()
    message(STATUS "NDI library not found: install the NDI Runtime or SDK, or set -DSYNOP_NDI_LIBRARY=/path/libndi.dylib")
  endif()
endif()
# The OMT libraries (ATC over OMT), put in the bundle from a folder that has them: libomt and its codec libvmx
if(APPLE)
  set(SYNOP_OMT_DIR "" CACHE PATH "A folder with libomt.dylib and libvmx.dylib, to put in the application")
  if(SYNOP_OMT_DIR)
    add_custom_command(TARGET Synop POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SYNOP_OMT_DIR}/libomt.dylib" "${SYNOP_OMT_DIR}/libvmx.dylib" "$<TARGET_BUNDLE_CONTENT_DIR:Synop>/Frameworks/"
      # Not in Frameworks: the signature of a bundle takes only code there
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SYNOP_OMT_DIR}/OMT-LICENSES.txt" "$<TARGET_BUNDLE_CONTENT_DIR:Synop>/Resources/OMT-LICENSES.txt"
      # They come unsigned from their build: signed before the bundle is
      COMMAND /usr/bin/codesign --force --sign - "$<TARGET_BUNDLE_CONTENT_DIR:Synop>/Frameworks/libomt.dylib" "$<TARGET_BUNDLE_CONTENT_DIR:Synop>/Frameworks/libvmx.dylib"
      VERBATIM)
  endif()
endif()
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
  target_link_libraries(synop_manager_test PRIVATE pxs::devicemanager_media pxs::atc pxs::timelineview)
    add_executable(synop_project_test test/project_test.cpp)
  target_include_directories(synop_project_test PRIVATE src)
  target_link_libraries(synop_project_test PRIVATE Qt6::Core)
  add_test(NAME project COMMAND synop_project_test)
  add_test(NAME manager COMMAND synop_manager_test)
  set_tests_properties(manager PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
