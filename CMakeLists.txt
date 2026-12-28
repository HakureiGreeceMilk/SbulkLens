cmake_minimum_required(VERSION 3.16)
project(SbulkLens VERSION 1.2.3 LANGUAGES CXX)

# Official toolchain is Clang + Full LTO (C++20). MSVC/GCC remain buildable, but C++20 is required.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

set(CORE_SOURCES
    src/util.cpp
    src/model.cpp
    src/scanner.cpp
    src/filter.cpp
    src/treemap.cpp
    src/render.cpp
    src/snapshot.cpp
    src/export.cpp
)

add_library(sbulklens_core STATIC ${CORE_SOURCES})
target_include_directories(sbulklens_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(sbulklens_core PUBLIC UNICODE _UNICODE WINVER=0x0601 _WIN32_WINNT=0x0601)
if(MINGW)
    target_compile_options(sbulklens_core PRIVATE -O2)
endif()
target_link_libraries(sbulklens_core PUBLIC gdiplus gdi32 ole32 uuid)

# Resource compilation. MSVC uses the normal RC language. GNU windres is invoked through
# a custom command so the old MinGW 4.9 windres (whose default preprocessor command breaks
# on paths containing spaces) can be driven reliably via an explicit PATH-resolved gcc.
if(MSVC)
    enable_language(RC)
    set(SBULKLENS_RESOURCE resources/sbulklens.rc)
else()
    find_program(SBULKLENS_WINDRES windres)
    if(SBULKLENS_WINDRES)
        get_filename_component(SBULKLENS_COMPILER_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
        set(SBULKLENS_RES ${CMAKE_BINARY_DIR}/sbulklens_resource.res)
        add_custom_command(
            OUTPUT ${SBULKLENS_RES}
            COMMAND ${CMAKE_COMMAND} -E env "PATH=${SBULKLENS_COMPILER_DIR}"
                    "${SBULKLENS_WINDRES}" --preprocessor=gcc
                    --preprocessor-arg=-x --preprocessor-arg=c++
                    --preprocessor-arg=-E --preprocessor-arg=-DRC_INVOKED
                    -i sbulklens.rc -O coff -o "${SBULKLENS_RES}"
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources
            DEPENDS resources/sbulklens.rc resources/sbulklens.ico resources/app.manifest
            VERBATIM
        )
        # windres -O coff produces a COFF object file. Mark it as an external object so
        # CMake passes it to the linker; otherwise the .res is generated but not linked
        # and the exe silently lacks icon/version resources.
        set_source_files_properties(${SBULKLENS_RES} PROPERTIES GENERATED TRUE EXTERNAL_OBJECT TRUE)
        set(SBULKLENS_RESOURCE ${SBULKLENS_RES})
    else()
        message(WARNING "windres not found; building without icon/manifest resources")
    endif()
endif()

set(GUI_SOURCES
    src/main.cpp
    src/toolbar.cpp
    src/treemap_window.cpp
    src/filter_dialog.cpp
    src/main_window.cpp
    src/main_window_ui.cpp
)

add_executable(SbulkLens WIN32 ${GUI_SOURCES} ${SBULKLENS_RESOURCE})
target_link_libraries(SbulkLens PRIVATE sbulklens_core comctl32 shell32 shlwapi uxtheme comdlg32 oleaut32 msimg32 advapi32)
if(MINGW)
    target_compile_options(SbulkLens PRIVATE -O2)
    target_link_options(SbulkLens PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()
if(MSVC)
    target_compile_options(SbulkLens PRIVATE /utf-8)
endif()

# Workspaces created by sandboxes may carry a Low Mandatory Level; executables built there
# inherit it and then run at Low integrity, where ShellExecute/Explorer activation fails and
# explorer.exe crashes (0xC0000142). Give the release exe a Medium integrity label so that
# opening files/folders in Explorer works normally. Best-effort so the build still succeeds
# if CMake itself runs inside a Low-integrity sandbox (see scripts/cmake_set_integrity.cmake).
if(WIN32)
    add_custom_command(TARGET SbulkLens POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-DEXE=$<TARGET_FILE:SbulkLens>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cmake_set_integrity.cmake"
        COMMENT "Setting Medium integrity label on SbulkLens.exe"
        VERBATIM)
endif()

enable_testing()
add_executable(sbulklens_tests tests/test_core.cpp)
target_link_libraries(sbulklens_tests PRIVATE sbulklens_core advapi32)
if(MINGW)
    target_compile_options(sbulklens_tests PRIVATE -O2)
    target_link_options(sbulklens_tests PRIVATE -static -static-libgcc -static-libstdc++)
endif()
if(MSVC)
    target_compile_options(sbulklens_tests PRIVATE /utf-8)
endif()
add_test(NAME sbulklens_core_tests COMMAND sbulklens_tests "${CMAKE_CURRENT_BINARY_DIR}/ctest_tmp")

# Standardized Clang + Full LTO configuration (-O3 -flto with LLD). All translation units and the
# final link step must carry -flto consistently for ld.lld to run full-program optimization.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(_tgt sbulklens_core SbulkLens sbulklens_tests)
        target_compile_options(${_tgt} PRIVATE -O3 -flto)
    endforeach()
    target_link_options(SbulkLens PRIVATE -flto -fuse-ld=lld)
    target_link_options(sbulklens_tests PRIVATE -flto -fuse-ld=lld)
endif()
