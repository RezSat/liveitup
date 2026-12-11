cmake_minimum_required(VERSION 3.24)
project(LiveItUp VERSION 0.1.6 LANGUAGES CXX)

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
