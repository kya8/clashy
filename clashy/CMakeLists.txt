cmake_minimum_required(VERSION 3.21)
project(clashy_shared LANGUAGES C CXX)

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "")
set(BUILD_TESTING OFF CACHE BOOL "")
if(LIBYAML_PREFIX)
    add_library(yaml STATIC IMPORTED)
    set_target_properties(yaml PROPERTIES
        IMPORTED_LOCATION "${LIBYAML_PREFIX}/lib/libyaml.a"
        INTERFACE_INCLUDE_DIRECTORIES "${LIBYAML_PREFIX}/include")
else()
    add_subdirectory(../third_party/libyaml libyaml EXCLUDE_FROM_ALL)
endif()

add_library(clashy_shared STATIC network.cpp configuration.cpp)
target_compile_features(clashy_shared PUBLIC cxx_std_23)
target_include_directories(clashy_shared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(clashy_shared PRIVATE yaml)
if(APPLE)
    target_sources(clashy_shared PRIVATE ../macos/Support/JavaScript.cpp)
    target_link_libraries(clashy_shared PRIVATE "-framework Network" "-framework JavaScriptCore" "-framework CoreFoundation")
else()
    set(QJS_ENABLE_INSTALL OFF CACHE BOOL "")
    add_subdirectory(../third_party/quickjs quickjs EXCLUDE_FROM_ALL)
    target_sources(clashy_shared PRIVATE javascript.cpp)
    target_link_libraries(clashy_shared PRIVATE qjs)
endif()

# Only the Windows and Linux clients opt into the desktop worker.
add_library(clashy_desktop STATIC EXCLUDE_FROM_ALL desktop/model.cpp desktop/client.cpp)
target_link_libraries(clashy_desktop PUBLIC clashy_shared)

if(MSVC)
    target_compile_options(clashy_shared PRIVATE /utf-8 /W4 /permissive-)
    target_compile_options(clashy_desktop PRIVATE /utf-8 /W4 /permissive-)
endif()
