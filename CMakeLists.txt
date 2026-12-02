cmake_minimum_required(VERSION 3.20)

project(NativePortForwarder VERSION 1.0.1 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(PortForwarder WIN32
    src/main.cpp
    src/main_window.cpp
    src/forwarder.cpp
    src/config.cpp
    src/json.cpp
    src/util.cpp
    src/app.rc
)

target_include_directories(PortForwarder PRIVATE src)

target_compile_definitions(PortForwarder PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

target_compile_options(PortForwarder PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /utf-8 /EHsc>
)

target_link_options(PortForwarder PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/MANIFEST:NO>
)

target_link_libraries(PortForwarder PRIVATE
    ws2_32
    comctl32
    shell32
    uxtheme
    gdi32
    user32
)

set_target_properties(PortForwarder PROPERTIES
    OUTPUT_NAME "PortForwarder"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_SOURCE_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_SOURCE_DIR}/bin"
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/pdb"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT PortForwarder)
