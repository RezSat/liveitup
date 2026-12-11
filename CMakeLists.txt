cmake_minimum_required(VERSION 3.24)
project(LiveItUp VERSION 0.1.6 LANGUAGES C CXX)

if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Use the Windows MSVC toolchain")
endif()
execute_process(
  COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/src/make-icon.ps1" "${CMAKE_CURRENT_BINARY_DIR}/liveitup.ico"
  COMMAND_ERROR_IS_FATAL ANY
)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/liveitup.rc" "101 ICON \"${CMAKE_CURRENT_BINARY_DIR}/liveitup.ico\"\n")
add_executable(LiveItUp WIN32 src/main.cpp "${CMAKE_CURRENT_BINARY_DIR}/liveitup.rc")
target_compile_features(LiveItUp PRIVATE cxx_std_17)
target_compile_definitions(LiveItUp PRIVATE UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
set_property(TARGET LiveItUp PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_options(LiveItUp PRIVATE /W4 /EHsc /utf-8)
target_link_libraries(LiveItUp PRIVATE d3d11 d3d9 dxva2 evr dxgi d3dcompiler mf mfplat mfreadwrite mfuuid windowscodecs ole32 oleaut32 shlwapi winhttp comctl32 comdlg32 shell32 dwmapi wtsapi32 user32 gdi32 advapi32 cabinet uuid)
enable_testing()
add_test(NAME media-and-process-policy COMMAND LiveItUp --self-test)

find_program(FXC fxc HINTS
  "$ENV{WindowsSdkVerBinPath}/x64"
  "C:/Program Files (x86)/Windows Kits/10/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
  REQUIRED)
foreach(stage vs ps)
  set(shader "${CMAKE_CURRENT_BINARY_DIR}/planar_${stage}.h")
  add_custom_command(OUTPUT "${shader}"
    COMMAND "${FXC}" /nologo /O3 /T "${stage}_4_0" /E "${stage}"
            /Vn "planar_${stage}" /Fh "${shader}" "${CMAKE_CURRENT_SOURCE_DIR}/src/shaders/planar.hlsl"
    DEPENDS src/shaders/planar.hlsl VERBATIM)
  target_sources(LiveItUp PRIVATE "${shader}")
endforeach()
target_include_directories(LiveItUp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(LiveItUp PRIVATE delayimp)
foreach(dll d3dcompiler_47 d3d9 dxva2 mfreadwrite mfplat mf winhttp)
  target_link_options(LiveItUp PRIVATE "/DELAYLOAD:${dll}.dll")
endforeach()

include(FetchContent)
FetchContent_Declare(lz4
  GIT_REPOSITORY https://github.com/lz4/lz4.git
  GIT_TAG ebb370ca83af193212df4dcbadcc5d87bc0de2f0
  SOURCE_SUBDIR lib)
FetchContent_MakeAvailable(lz4)
target_sources(LiveItUp PRIVATE "${lz4_SOURCE_DIR}/lib/lz4.c")
target_include_directories(LiveItUp PRIVATE "${lz4_SOURCE_DIR}/lib")
add_test(NAME rgb-block-reconstruction COMMAND LiveItUp --test-rgb)
