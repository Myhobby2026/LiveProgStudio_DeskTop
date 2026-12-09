cmake_minimum_required(VERSION 3.20)
project(LiveProgStudio LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the exe must run without a VS2026 redistributable installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(WDL ${CMAKE_CURRENT_SOURCE_DIR}/third_party/wdl/WDL)

# ---- Cockos EEL2 VM (vendored, zlib-style license) -------------------------
add_library(eel2 STATIC
  ${WDL}/eel2/nseel-caltab.c
  ${WDL}/eel2/nseel-cfunc.c
  ${WDL}/eel2/nseel-compiler.c
  ${WDL}/eel2/nseel-eval.c
  ${WDL}/eel2/nseel-lextab.c
  ${WDL}/eel2/nseel-ram.c
  ${WDL}/eel2/nseel-yylex.c
  ${WDL}/fft.c
)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  # Hand-written x64 code generator (shipped pre-assembled by WDL).
  target_sources(eel2 PRIVATE ${WDL}/eel2/asm-nseel-x64.obj)
endif()
target_include_directories(eel2 PUBLIC ${WDL})
target_compile_definitions(eel2 PUBLIC WDL_FFT_REALSIZE=8 NSEEL_LOOPFUNC_SUPPORT_MAXLEN=0)
if(MSVC)
  target_compile_options(eel2 PRIVATE /W0)
  target_compile_definitions(eel2 PRIVATE _CRT_SECURE_NO_WARNINGS)
  # WDL's asm object is not LTCG-clean.
  target_compile_options(eel2 PRIVATE /GL-)
  set_target_properties(eel2 PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
endif()

# ---- Script runtime --------------------------------------------------------
add_library(lpengine STATIC src/eel_engine.cpp)
target_include_directories(lpengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(lpengine PUBLIC eel2)

# ---- GUI toolkit -----------------------------------------------------------
add_library(imgui STATIC
  third_party/imgui/imgui.cpp
  third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp
  third_party/imgui/imgui_widgets.cpp
  third_party/imgui/backends/imgui_impl_win32.cpp
  third_party/imgui/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC third_party/imgui third_party/imgui/backends)
target_link_libraries(imgui PUBLIC d3d11 dxgi)
if(MSVC)
  target_compile_options(imgui PRIVATE /W0)
endif()

add_library(textedit STATIC third_party/TextEditor.cpp)
target_include_directories(textedit PUBLIC third_party)
target_link_libraries(textedit PUBLIC imgui)
if(MSVC)
  target_compile_options(textedit PRIVATE /W0)
endif()

# ---- Desktop application ----------------------------------------------------
add_executable(LiveProgStudio WIN32
  src/main.cpp
  src/app.cpp
  src/audio.cpp
  src/native_dsp.cpp
)
target_link_libraries(LiveProgStudio PRIVATE lpengine imgui textedit comdlg32 shell32 ole32)
target_compile_definitions(LiveProgStudio PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(LiveProgStudio PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/res)
if(WIN32)
  # Embedded icon: shows on the exe, shortcut and taskbar.
  target_sources(LiveProgStudio PRIVATE res/app.rc)
endif()
if(MSVC)
  target_compile_options(LiveProgStudio PRIVATE /W3)
endif()
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT LiveProgStudio)

# ---- Native C++ DSP SDK contract test -------------------------------------
enable_testing()
add_executable(native_dsp_sdk_test tests/native_dsp_sdk_test.cpp)
target_include_directories(native_dsp_sdk_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME native_dsp_sdk_test COMMAND native_dsp_sdk_test)

# ---- Headless verification tool -------------------------------------------
add_executable(eelprobe tools/probe.cpp)
target_link_libraries(eelprobe PRIVATE lpengine)

# ---- App resources ---------------------------------------------------------
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../assets/Liveprog)
  file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/../assets/Liveprog
       DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/scripts)
else()
  message(WARNING "Optional ../assets/Liveprog folder not found; building without bundled scripts")
  file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/scripts)
endif()

# Keep the app, the copied scripts and the probe next to each other.
add_custom_command(TARGET LiveProgStudio POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          ${CMAKE_CURRENT_BINARY_DIR}/scripts
          $<TARGET_FILE_DIR:LiveProgStudio>/scripts
  COMMAND ${CMAKE_COMMAND} -E copy
          ${CMAKE_CURRENT_SOURCE_DIR}/src/lp_dsp_api.h
          $<TARGET_FILE_DIR:LiveProgStudio>/lp_dsp_api.h)
