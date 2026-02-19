cmake_minimum_required(VERSION 3.20)
project(SampleD3D12 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)

# WinPixEventRuntime — download from NuGet at configure time
set(PIX_VERSION "1.0.240308001")
set(PIX_PKG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/packages/WinPixEventRuntime.${PIX_VERSION}")
set(PIX_NUPKG   "${CMAKE_CURRENT_SOURCE_DIR}/packages/WinPixEventRuntime.${PIX_VERSION}.nupkg")

if(NOT EXISTS "${PIX_PKG_DIR}/Include/WinPixEventRuntime/pix3.h")
    message(STATUS "Downloading WinPixEventRuntime ${PIX_VERSION} from NuGet...")
    file(DOWNLOAD
        "https://www.nuget.org/api/v2/package/WinPixEventRuntime/${PIX_VERSION}"
        "${PIX_NUPKG}"
        SHOW_PROGRESS
        STATUS DL_STATUS
    )
    list(GET DL_STATUS 0 DL_CODE)
    if(NOT DL_CODE EQUAL 0)
        message(FATAL_ERROR "Failed to download WinPixEventRuntime: ${DL_STATUS}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${PIX_NUPKG}" DESTINATION "${PIX_PKG_DIR}")
    file(REMOVE "${PIX_NUPKG}")
    message(STATUS "WinPixEventRuntime extracted to ${PIX_PKG_DIR}")
endif()

add_executable(sample_d3d12 WIN32 main.cpp)

target_compile_definitions(sample_d3d12 PRIVATE USE_PIX)
target_include_directories(sample_d3d12 PRIVATE "${PIX_PKG_DIR}/Include/WinPixEventRuntime")
target_link_directories(sample_d3d12 PRIVATE "${PIX_PKG_DIR}/bin/x64")
target_link_libraries(sample_d3d12 PRIVATE d3d12 dxgi d3dcompiler WinPixEventRuntime)

# Copy WinPixEventRuntime.dll next to the exe
add_custom_command(TARGET sample_d3d12 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PIX_PKG_DIR}/bin/x64/WinPixEventRuntime.dll"
        "$<TARGET_FILE_DIR:sample_d3d12>"
)
