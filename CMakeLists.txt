cmake_minimum_required(VERSION 3.25)
project(FrankyRenderer LANGUAGES CXX RC)

if(NOT WIN32)
  message(FATAL_ERROR "FrankyRenderer is a Windows DirectShow renderer.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(FRANKY_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(FRANKY_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(FRANKY_LIBDIR "${CMAKE_CURRENT_BINARY_DIR}/lib")
file(MAKE_DIRECTORY "${FRANKY_GENERATED}/build" "${FRANKY_LIBDIR}")

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  set(FRANKY_DEFAULT_MSYS "${FRANKY_SRC}/deps/msys/ucrt64")
  set(FRANKY_DEFAULT_LAV "${FRANKY_SRC}/deps/lavffmpeg")
  set(FRANKY_MACHINE x64)
else()
  set(FRANKY_DEFAULT_MSYS "${FRANKY_SRC}/deps/msys/mingw32")
  set(FRANKY_DEFAULT_LAV "${FRANKY_SRC}/deps/lavffmpeg-win32")
  set(FRANKY_MACHINE x86)
endif()
set(FRANKY_MSYS_ROOT "${FRANKY_DEFAULT_MSYS}" CACHE PATH "MSYS2 SDK root for this architecture")
set(FRANKY_LAV_ROOT "${FRANKY_DEFAULT_LAV}" CACHE PATH "lavffmpeg root for this architecture")
set(FRANKY_MSYS_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/msys-include")
file(REMOVE_RECURSE "${FRANKY_MSYS_INCLUDE}")
file(MAKE_DIRECTORY "${FRANKY_MSYS_INCLUDE}")
foreach(folder libplacebo libdovi shaderc spirv_cross)
  if(EXISTS "${FRANKY_MSYS_ROOT}/include/${folder}")
    file(COPY "${FRANKY_MSYS_ROOT}/include/${folder}" DESTINATION "${FRANKY_MSYS_INCLUDE}")
  endif()
endforeach()
file(GLOB FRANKY_MSYS_HEADERS
  "${FRANKY_MSYS_ROOT}/include/lcms2.h"
  "${FRANKY_MSYS_ROOT}/include/lcms2_fast_float.h"
  "${FRANKY_MSYS_ROOT}/include/lcms2_plugin.h")
if(FRANKY_MSYS_HEADERS)
  file(COPY ${FRANKY_MSYS_HEADERS} DESTINATION "${FRANKY_MSYS_INCLUDE}")
endif()

find_package(Python3 3.15 REQUIRED COMPONENTS Interpreter)

if(NOT CMAKE_AR)
  message(FATAL_ERROR "CMAKE_AR is required to create import libraries.")
endif()

set(FRANKY_PLACEBO_DLL "${FRANKY_MSYS_ROOT}/bin/libplacebo-420.dll")
if(NOT EXISTS "${FRANKY_PLACEBO_DLL}")
  message(FATAL_ERROR
    "Missing ${FRANKY_PLACEBO_DLL}. Restore matching ${FRANKY_MACHINE} libplacebo/MSYS2 files first.")
endif()
foreach(required
    "${FRANKY_LAV_ROOT}/include"
    "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
    "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
    "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
    "${FRANKY_LAV_ROOT}/lib/libdovi.lib")
  if(NOT EXISTS "${required}")
    message(FATAL_ERROR
      "Missing ${required}. Restore matching ${FRANKY_MACHINE} lavffmpeg files first.")
  endif()
endforeach()

execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${FRANKY_SRC}/Tools/cmake_import_libs.py"
          --machine "${FRANKY_MACHINE}"
          --libexe "${CMAKE_AR}"
          --msys "${FRANKY_MSYS_ROOT}"
          --lav "${FRANKY_LAV_ROOT}"
          --out "${FRANKY_LIBDIR}"
  RESULT_VARIABLE FRANKY_IMPORT_RESULT
  OUTPUT_VARIABLE FRANKY_IMPORT_OUTPUT
  ERROR_VARIABLE FRANKY_IMPORT_ERROR)
if(NOT FRANKY_IMPORT_RESULT EQUAL 0)
  message(FATAL_ERROR "Import library setup failed:\n${FRANKY_IMPORT_OUTPUT}${FRANKY_IMPORT_ERROR}")
endif()

file(GLOB FRANKY_FXC_CANDIDATES
  "C:/Program Files (x86)/Windows Kits/10/bin/*/x64/fxc.exe"
  "C:/Program Files (x86)/Windows Kits/10/bin/*/x86/fxc.exe")
if(NOT FRANKY_FXC_CANDIDATES)
  message(FATAL_ERROR "Windows SDK fxc.exe was not found.")
endif()
list(SORT FRANKY_FXC_CANDIDATES)
list(GET FRANKY_FXC_CANDIDATES -1 FRANKY_FXC)

set(FRANKY_OVERLAY_HLSL "${FRANKY_SRC}/Shaders/Overlay.hlsl")
set(FRANKY_UNPACK_HLSL "${FRANKY_SRC}/Shaders/Unpack422.hlsl")
set(FRANKY_OVERLAY_HEADERS
  "${FRANKY_GENERATED}/build/OverlayVS.h"
  "${FRANKY_GENERATED}/build/OverlayPS.h"
  "${FRANKY_GENERATED}/build/OverlayFullscreen.h"
  "${FRANKY_GENERATED}/build/OverlayAlpha.h"
  "${FRANKY_GENERATED}/build/Unpack422.h")

add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/build/OverlayVS.h"
  COMMAND "${FRANKY_FXC}" /nologo /T vs_4_0 /E vertex_main /O3
          /Fh "${FRANKY_GENERATED}/build/OverlayVS.h" /Vn OverlayVS "${FRANKY_OVERLAY_HLSL}"
  DEPENDS "${FRANKY_OVERLAY_HLSL}"
  VERBATIM)
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/build/OverlayPS.h"
  COMMAND "${FRANKY_FXC}" /nologo /T ps_4_0 /E pixel_main /O3
          /Fh "${FRANKY_GENERATED}/build/OverlayPS.h" /Vn OverlayPS "${FRANKY_OVERLAY_HLSL}"
  DEPENDS "${FRANKY_OVERLAY_HLSL}"
  VERBATIM)
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/build/OverlayFullscreen.h"
  COMMAND "${FRANKY_FXC}" /nologo /T vs_4_0 /E fullscreen_main /O3
          /Fh "${FRANKY_GENERATED}/build/OverlayFullscreen.h" /Vn OverlayFullscreen "${FRANKY_OVERLAY_HLSL}"
  DEPENDS "${FRANKY_OVERLAY_HLSL}"
  VERBATIM)
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/build/OverlayAlpha.h"
  COMMAND "${FRANKY_FXC}" /nologo /T ps_4_0 /E alpha_main /O3
          /Fh "${FRANKY_GENERATED}/build/OverlayAlpha.h" /Vn OverlayAlpha "${FRANKY_OVERLAY_HLSL}"
  DEPENDS "${FRANKY_OVERLAY_HLSL}"
  VERBATIM)
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/build/Unpack422.h"
  COMMAND "${FRANKY_FXC}" /nologo /T cs_5_0 /E unpack422 /O3
          /Fh "${FRANKY_GENERATED}/build/Unpack422.h" /Vn Unpack422 "${FRANKY_UNPACK_HLSL}"
  DEPENDS "${FRANKY_UNPACK_HLSL}"
  VERBATIM)

file(GLOB FRANKY_PO_FILES "${CMAKE_CURRENT_SOURCE_DIR}/translations/*.po")
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/translations.rc"
  COMMAND "${Python3_EXECUTABLE}" "${FRANKY_SRC}/Tools/translations.py" rc "${FRANKY_GENERATED}/translations.rc"
  DEPENDS "${FRANKY_SRC}/Tools/translations.py" ${FRANKY_PO_FILES}
  VERBATIM)
add_custom_command(
  OUTPUT "${FRANKY_GENERATED}/BuildLabel.h"
  COMMAND "${Python3_EXECUTABLE}" "${FRANKY_SRC}/Tools/build_label.py" "${FRANKY_GENERATED}/BuildLabel.h"
  DEPENDS "${FRANKY_SRC}/Tools/build_label.py"
  VERBATIM)
add_custom_target(franky_generated DEPENDS
  ${FRANKY_OVERLAY_HEADERS}
  "${FRANKY_GENERATED}/translations.rc"
  "${FRANKY_GENERATED}/BuildLabel.h")

function(franky_runtime_output target)
  set_target_properties(${target} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/lib/$<CONFIG>"
    PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin/$<CONFIG>")
endfunction()

function(franky_compile_options target)
  target_compile_options(${target} PRIVATE
    /utf-8 /W4 /EHsc /FS
    $<$<CONFIG:Release>:/O2>
    $<$<CONFIG:RelWithDebInfo>:/O2>
    $<$<CONFIG:MinSizeRel>:/O1>)
  target_compile_definitions(${target} PRIVATE
    UNICODE _UNICODE _WIN32_WINNT=0x0A00 NOMINMAX)
  target_include_directories(${target} PRIVATE
    "${FRANKY_GENERATED}"
    "${FRANKY_SRC}"
    "${FRANKY_MSYS_INCLUDE}"
    "${FRANKY_LAV_ROOT}/include"
    "${FRANKY_SRC}/DirectShow/external/BaseClasses")
endfunction()

set(FRANKY_BASECLASSES_DIR "${FRANKY_SRC}/DirectShow/external/BaseClasses")
add_library(BaseClasses STATIC
  "${FRANKY_BASECLASSES_DIR}/amextra.cpp"
  "${FRANKY_BASECLASSES_DIR}/amfilter.cpp"
  "${FRANKY_BASECLASSES_DIR}/amvideo.cpp"
  "${FRANKY_BASECLASSES_DIR}/arithutil.cpp"
  "${FRANKY_BASECLASSES_DIR}/combase.cpp"
  "${FRANKY_BASECLASSES_DIR}/cprop.cpp"
  "${FRANKY_BASECLASSES_DIR}/ctlutil.cpp"
  "${FRANKY_BASECLASSES_DIR}/ddmm.cpp"
  "${FRANKY_BASECLASSES_DIR}/dllentry.cpp"
  "${FRANKY_BASECLASSES_DIR}/dllsetup.cpp"
  "${FRANKY_BASECLASSES_DIR}/guidutil.cpp"
  "${FRANKY_BASECLASSES_DIR}/mtype.cpp"
  "${FRANKY_BASECLASSES_DIR}/outputq.cpp"
  "${FRANKY_BASECLASSES_DIR}/perflog.cpp"
  "${FRANKY_BASECLASSES_DIR}/pstream.cpp"
  "${FRANKY_BASECLASSES_DIR}/pullpin.cpp"
  "${FRANKY_BASECLASSES_DIR}/refclock.cpp"
  "${FRANKY_BASECLASSES_DIR}/renbase.cpp"
  "${FRANKY_BASECLASSES_DIR}/schedule.cpp"
  "${FRANKY_BASECLASSES_DIR}/seekpt.cpp"
  "${FRANKY_BASECLASSES_DIR}/source.cpp"
  "${FRANKY_BASECLASSES_DIR}/stdafx.cpp"
  "${FRANKY_BASECLASSES_DIR}/strmctl.cpp"
  "${FRANKY_BASECLASSES_DIR}/sysclock.cpp"
  "${FRANKY_BASECLASSES_DIR}/transfrm.cpp"
  "${FRANKY_BASECLASSES_DIR}/transip.cpp"
  "${FRANKY_BASECLASSES_DIR}/videoctl.cpp"
  "${FRANKY_BASECLASSES_DIR}/vtrans.cpp"
  "${FRANKY_BASECLASSES_DIR}/winctrl.cpp"
  "${FRANKY_BASECLASSES_DIR}/winutil.cpp"
  "${FRANKY_BASECLASSES_DIR}/wxdebug.cpp"
  "${FRANKY_BASECLASSES_DIR}/wxlist.cpp"
  "${FRANKY_BASECLASSES_DIR}/wxutil.cpp")
target_include_directories(BaseClasses PUBLIC "${FRANKY_BASECLASSES_DIR}")
target_compile_definitions(BaseClasses PRIVATE
  _LIB UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
  _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0601 WINVER=0x0601)
target_compile_options(BaseClasses PRIVATE /utf-8 /W3 /EHsc /wd4244 /wd4838 /wd4100 /wd4201)
target_precompile_headers(BaseClasses PRIVATE "${FRANKY_BASECLASSES_DIR}/streams.h")
target_link_libraries(BaseClasses PUBLIC strmiids winmm)
franky_runtime_output(BaseClasses)

set(FRANKY_RENDERER_SOURCES
  "${FRANKY_SRC}/DolbyVision/Processor.cpp"
  "${FRANKY_SRC}/Renderer/Backend.cpp"
  "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
  "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
  "${FRANKY_SRC}/Renderer/MediaSampleSideData.cpp"
  "${FRANKY_SRC}/Renderer/SideDataAllocator.cpp"
  "${FRANKY_SRC}/Settings/Settings.cpp"
  "${FRANKY_SRC}/Renderer/Filter.cpp"
  "${FRANKY_SRC}/UI/Direct2DSettingsHost.cpp"
  "${FRANKY_SRC}/UI/Direct2DSettingsPage.cpp"
  "${FRANKY_SRC}/Renderer/dllmain.cpp"
  "${FRANKY_SRC}/Renderer/Renderer.rc")
add_library(FrankyRenderer SHARED ${FRANKY_RENDERER_SOURCES})
add_dependencies(FrankyRenderer franky_generated)
franky_compile_options(FrankyRenderer)
set_source_files_properties("${FRANKY_SRC}/Renderer/Renderer.rc" PROPERTIES
  OBJECT_DEPENDS "${FRANKY_GENERATED}/translations.rc")
set_property(SOURCE "${FRANKY_SRC}/Renderer/Renderer.rc" APPEND PROPERTY
  INCLUDE_DIRECTORIES "${FRANKY_GENERATED}")
set_target_properties(FrankyRenderer PROPERTIES
  OUTPUT_NAME FrankyRenderer
  PREFIX ""
  SUFFIX ".ax")
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  target_link_options(FrankyRenderer PRIVATE /LARGEADDRESSAWARE)
endif()
target_link_options(FrankyRenderer PRIVATE
  "/DEF:${FRANKY_SRC}/Renderer/Renderer.def"
  $<$<CONFIG:Release>:/LTCG>)
target_compile_options(FrankyRenderer PRIVATE $<$<CONFIG:Release>:/GL>)
target_link_libraries(FrankyRenderer PRIVATE
  BaseClasses
  "${FRANKY_LIBDIR}/libplacebo.lib"
  "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
  "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
  "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
  "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
  d3dcompiler d2d1 dwrite comdlg32 strmiids d3d11 dxgi
  user32 gdi32 ole32 oleaut32 advapi32 winmm uuid)
franky_runtime_output(FrankyRenderer)

add_custom_command(TARGET FrankyRenderer POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:FrankyRenderer>/shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory
          "${FRANKY_SRC}/Shaders/PlayKit"
          "$<TARGET_FILE_DIR:FrankyRenderer>/shaders/PlayKit"
  COMMENT "Copying PlayKit shaders")

file(GLOB FRANKY_MSYS_DLLS "${FRANKY_MSYS_ROOT}/bin/*.dll")
file(GLOB FRANKY_LAV_DLLS "${FRANKY_LAV_ROOT}/bin/*.dll")
foreach(dll ${FRANKY_MSYS_DLLS} ${FRANKY_LAV_DLLS})
  add_custom_command(TARGET FrankyRenderer POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${dll}" "$<TARGET_FILE_DIR:FrankyRenderer>")
endforeach()

# The second PlayKit copy above is redundant; keep shaders/PlayKit as the product layout.
# CustomShaders looks beside the module for shaders/PlayKit.

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FrankyTests.cmake")
