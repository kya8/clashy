cmake_minimum_required(VERSION 3.22)
project(clashy_linux LANGUAGES C CXX)

add_subdirectory(../clashy shared)
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(nlohmann_json 3.10 REQUIRED)
pkg_check_modules(DESKTOP REQUIRED IMPORTED_TARGET
    libadwaita-1>=1.6 gtk4-wayland>=4.16 libcurl>=7.85 gio-unix-2.0)
find_program(RESOURCE_COMPILER glib-compile-resources REQUIRED)

set(data "${CMAKE_CURRENT_SOURCE_DIR}/data")
set(assets "${CMAKE_CURRENT_SOURCE_DIR}/../macos/Clashy/Assets.xcassets")
add_custom_command(OUTPUT resources.c
    COMMAND "${RESOURCE_COMPILER}" "${data}/resources.xml"
        --sourcedir "${data}" --sourcedir "${assets}"
        --dependency-file resources.d --target resources.c --generate-source
    DEPENDS "${data}/resources.xml" DEPFILE resources.d VERBATIM)

add_custom_command(OUTPUT tun_hash.hpp clashy-tun TunNotices.txt
    COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/packaging/helper.sh" "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS helper/go.mod helper/go.sum helper/main.go helper/network.go
        packaging/helper.sh "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/mihomo-notices.py" VERBATIM)
add_executable(clashy resources.c tun_hash.hpp src/main.cpp src/window.cpp src/views.cpp src/editors.cpp
    src/live.cpp src/tray.cpp src/storage.cpp src/core.cpp src/proxy.cpp src/tun.cpp)
target_include_directories(clashy PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(clashy PRIVATE clashy_desktop Threads::Threads
    PkgConfig::DESKTOP nlohmann_json::nlohmann_json)
target_compile_options(clashy PRIVATE -Wall -Wextra)
set(CLASHY_REVISION "Development build" CACHE STRING "Clashy version and commit date")
target_compile_definitions(clashy PRIVATE CLASHY_REVISION="${CLASHY_REVISION}"
    CLASHY_BUILD="Linux · ${CMAKE_SYSTEM_PROCESSOR} · $<CONFIG>")
install(TARGETS clashy RUNTIME DESTINATION bin)
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/clashy-tun" DESTINATION bin)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/TunNotices.txt" DESTINATION share/licenses)
install(PROGRAMS packaging/clashy.sh DESTINATION . RENAME clashy)
install(PROGRAMS packaging/integrate.sh DESTINATION .)
install(FILES "${assets}/AppIcon.appiconset/AppIcon-512.png" DESTINATION share RENAME clashy.png)

# A single inherited search path also covers GIO and GdkPixbuf modules.
target_link_options(clashy PRIVATE -Wl,--disable-new-dtags)
set_target_properties(clashy PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
