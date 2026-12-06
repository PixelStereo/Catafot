cmake_minimum_required(VERSION 3.21)
project(Lookoutix VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network Multimedia)
set(PXS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/pxs-qt EXCLUDE_FROM_ALL)

add_executable(Lookoutix WIN32 MACOSX_BUNDLE src/main.cpp)
target_link_libraries(Lookoutix PRIVATE pxs::devices pxs::oscclient pxs::midi pxs::dmxout pxs::dmxoutview pxs::dmxnet pxs::dmxview pxs::timecode pxs::theme pxs::widgets Qt6::Widgets Qt6::Multimedia)
# macOS asks the user before an application listens to an audio input (LTC, the level of a device)
set_target_properties(Lookoutix PROPERTIES MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/packaging/Info.plist)
