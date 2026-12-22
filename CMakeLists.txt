cmake_minimum_required(VERSION 4.3)
project(mg75_pro LANGUAGES C CXX)

set(MG75_AUI_DIR "C:/custom/code/AppleUIKit" CACHE PATH "AppleUIKit source directory")
# The SF Symbols the app draws, added to AppleUIKit's symbol catalog.
set(AUI_APP_SYMBOL_LISTS "${CMAKE_CURRENT_SOURCE_DIR}/symbols.txt" CACHE STRING "" FORCE)
add_subdirectory("${MG75_AUI_DIR}" AppleUIKit EXCLUDE_FROM_ALL)

include(FetchContent)
# libusb/hidapi 0.16.0 (exact same pinned version as rode-mic)
FetchContent_Declare(hidapi
    URL https://codeload.github.com/libusb/hidapi/tar.gz/750c87abb03282a237297052b84522e6bb3c0616
    URL_HASH SHA256=8dc2d534ba3384df3dcfc3cf6e8546cbcc9ea58ec9d856b23307b1e9e207f7f3
    EXCLUDE_FROM_ALL)
block()
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(hidapi)
endblock()

add_library(mg75 STATIC src/mg75.cpp src/profile.cpp src/profile_store.cpp src/lights.cpp src/app_settings.cpp src/live_monitor.cpp src/usb_info.cpp)
set_target_properties(mg75 PROPERTIES CXX_EXTENSIONS OFF)
target_compile_features(mg75 PUBLIC cxx_std_23)
target_include_directories(mg75 PUBLIC src)
target_link_libraries(mg75 PRIVATE hidapi::winapi cfgmgr32 user32)

add_executable(mg75-pro src/main.cpp src/guide.cpp)
set_target_properties(mg75-pro PROPERTIES CXX_EXTENSIONS OFF)
target_link_libraries(mg75-pro PRIVATE AppleUIKit::AppleUIKit AppleUIKit::Syntax mg75)
target_link_options(mg75-pro PRIVATE -Wl,/SUBSYSTEM:WINDOWS -Wl,/ENTRY:mainCRTStartup)

# The command-line probe is not in the public repository.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/mg75-probe.cpp")
    add_executable(mg75-probe EXCLUDE_FROM_ALL tools/mg75-probe.cpp)
    set_target_properties(mg75-probe PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(mg75-probe PRIVATE mg75 hidapi::winapi)
endif()
