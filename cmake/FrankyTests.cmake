enable_testing()

set(FRANKY_TEST_DRIVER "${FRANKY_SRC}/Tests/ctest_driver.py")

add_library(franky_backend OBJECT
  "${FRANKY_SRC}/Renderer/Backend.cpp"
  "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
  "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  "${FRANKY_SRC}/Settings/Settings.cpp")
add_dependencies(franky_backend franky_generated)
franky_compile_options(franky_backend)
set_target_properties(franky_backend PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(franky_backend_pixels OBJECT
  "${FRANKY_SRC}/Renderer/Backend.cpp"
  "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
  "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  "${FRANKY_SRC}/Settings/Settings.cpp")
add_dependencies(franky_backend_pixels franky_generated)
franky_compile_options(franky_backend_pixels)
target_compile_definitions(franky_backend_pixels PRIVATE PLACEBO_TEST_PRESENT_PIXELS)
set_target_properties(franky_backend_pixels PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(franky_filter_pixels OBJECT
  "${FRANKY_SRC}/Renderer/Filter.cpp"
  "${FRANKY_SRC}/Renderer/Backend.cpp"
  "${FRANKY_SRC}/DolbyVision/Processor.cpp"
  "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
  "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
  "${FRANKY_SRC}/Renderer/MediaSampleSideData.cpp"
  "${FRANKY_SRC}/Renderer/SideDataAllocator.cpp"
  "${FRANKY_SRC}/Settings/Settings.cpp"
  "${FRANKY_SRC}/UI/Direct2DSettingsHost.cpp"
  "${FRANKY_SRC}/UI/Direct2DSettingsPage.cpp")
add_dependencies(franky_filter_pixels franky_generated)
franky_compile_options(franky_filter_pixels)
target_compile_definitions(franky_filter_pixels PRIVATE PLACEBO_TEST_PRESENT_PIXELS)
set_target_properties(franky_filter_pixels PROPERTIES POSITION_INDEPENDENT_CODE ON)

function(franky_add_test name)
  cmake_parse_arguments(TEST
    "GPU;NO_RUN;NEEDS_AX;SHADERS"
    "RUNNER;TIMEOUT;LABEL"
    "SOURCES;OBJECTS;LIBS;DEFINES;ARGS;SKIP_UNLESS"
    ${ARGN})
  if(NOT TEST_SOURCES)
    set(TEST_SOURCES "${FRANKY_SRC}/Tests/${name}.cpp")
  endif()
  add_executable(${name} ${TEST_SOURCES})
  add_dependencies(${name} FrankyRenderer)
  franky_compile_options(${name})
  if(TEST_DEFINES)
    target_compile_definitions(${name} PRIVATE ${TEST_DEFINES})
  endif()
  if(TEST_OBJECTS)
    target_link_libraries(${name} PRIVATE ${TEST_OBJECTS})
  endif()
  if(TEST_LIBS)
    target_link_libraries(${name} PRIVATE ${TEST_LIBS})
  endif()
  franky_runtime_output(${name})

  if(TEST_NO_RUN)
    return()
  endif()
  if(NOT TEST_TIMEOUT)
    set(TEST_TIMEOUT 60)
  endif()
  set(driver_args
    --bin-dir "$<TARGET_FILE_DIR:${name}>"
    --test "${name}"
    --cwd "${CMAKE_CURRENT_SOURCE_DIR}")
  if(TEST_RUNNER)
    list(APPEND driver_args --runner "${TEST_RUNNER}")
  endif()
  if(TEST_SKIP_UNLESS)
    foreach(required ${TEST_SKIP_UNLESS})
      list(APPEND driver_args --skip-unless "${required}")
    endforeach()
  endif()
  if(TEST_ARGS)
    list(APPEND driver_args -- ${TEST_ARGS})
  endif()
  add_test(NAME ${name}
    COMMAND "${Python3_EXECUTABLE}" "${FRANKY_TEST_DRIVER}" ${driver_args})
  set_tests_properties(${name} PROPERTIES
    TIMEOUT ${TEST_TIMEOUT}
    SKIP_RETURN_CODE 77)
  if(TEST_GPU)
    set_tests_properties(${name} PROPERTIES RESOURCE_LOCK gpu RUN_SERIAL TRUE)
  elseif(TEST_SHADERS)
    set_tests_properties(${name} PROPERTIES RESOURCE_LOCK shaders)
  endif()
  if(TEST_LABEL)
    set_tests_properties(${name} PROPERTIES LABELS "${TEST_LABEL}")
  endif()
endfunction()

set(FRANKY_PLACEBO_LIBS "${FRANKY_LIBDIR}/libplacebo.lib")
set(FRANKY_GPU_LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi user32 advapi32)
set(FRANKY_BACKEND_LIBS franky_backend ${FRANKY_GPU_LIBS})
set(FRANKY_PIXEL_LIBS franky_backend_pixels ${FRANKY_GPU_LIBS})
set(FRANKY_FILTER_LIBS
  franky_filter_pixels BaseClasses
  ${FRANKY_PLACEBO_LIBS}
  "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
  "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
  "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
  "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
  d3dcompiler d2d1 dwrite comdlg32 strmiids d3d11 dxgi
  user32 gdi32 ole32 oleaut32 advapi32 winmm uuid)

franky_add_test(test_filter
  GPU
  TIMEOUT 90
  LIBS BaseClasses strmiids d3d11 user32 gdi32 ole32 oleaut32 winmm uuid advapi32)
franky_add_test(test_filter_gpu
  SOURCES "${FRANKY_SRC}/Tests/test_filter.cpp"
  GPU
  TIMEOUT 90
  ARGS --gpu
  LIBS BaseClasses strmiids d3d11 user32 gdi32 ole32 oleaut32 winmm uuid advapi32)

# Existing test_filter scenarios. Each one reuses the same executable.
function(franky_add_filter_scenario name)
  cmake_parse_arguments(SCENARIO "GPU" "TIMEOUT" "ARGS" ${ARGN})
  if(NOT SCENARIO_TIMEOUT)
    set(SCENARIO_TIMEOUT 90)
  endif()
  add_test(NAME ${name}
    COMMAND "${Python3_EXECUTABLE}" "${FRANKY_TEST_DRIVER}"
      --bin-dir "$<TARGET_FILE_DIR:test_filter>"
      --test test_filter
      --cwd "${CMAKE_CURRENT_SOURCE_DIR}"
      -- ${SCENARIO_ARGS})
  set_tests_properties(${name} PROPERTIES
    TIMEOUT ${SCENARIO_TIMEOUT}
    SKIP_RETURN_CODE 77
    RESOURCE_LOCK gpu
    RUN_SERIAL TRUE)
endfunction()

foreach(scenario
    nv12 p016 srv interlaced bff weave eos yadif force-bff motion sharpen
    startup mpcbe-owner focus mixed-weave mixed-order field-duration frame-step
    sparse hiccup small-queues profile-key control hdr-source still snapshot)
  franky_add_filter_scenario(test_filter_${scenario} ARGS --${scenario})
endforeach()
franky_add_filter_scenario(test_filter_measure TIMEOUT 180 ARGS --measure)
franky_add_filter_scenario(test_filter_queue_change TIMEOUT 180 ARGS --queue-change)
franky_add_filter_scenario(test_filter_dvd TIMEOUT 180 ARGS --dvd)
franky_add_filter_scenario(test_filter_gpu_nv12 ARGS --gpu --nv12)
franky_add_filter_scenario(test_filter_gpu_p016 ARGS --gpu --p016)
franky_add_filter_scenario(test_filter_gpu_srv ARGS --gpu --srv)
franky_add_filter_scenario(test_filter_flush_race ARGS --gpu --flush-race)

franky_add_test(test_sdr_present RUNNER sdr-present GPU DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_gamma_present RUNNER gamma-present GPU DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_sdr_target RUNNER sdr-target GPU OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS})
franky_add_test(test_tonal RUNNER tonal GPU OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS})
franky_add_test(test_color_mapping RUNNER color-mapping GPU OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS})
franky_add_test(test_hdr_rolloff RUNNER hdr-rolloff GPU OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS})
franky_add_test(test_fp16_present RUNNER fp16-present GPU DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_hdr_display_peak RUNNER hdr-display-peak GPU TIMEOUT 90 DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_rtx_motion RUNNER rtx-motion GPU TIMEOUT 90 DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_output_consistency RUNNER output-consistency GPU TIMEOUT 90 DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_input_consistency RUNNER input-consistency GPU DEFINES PLACEBO_TEST_PRESENT_PIXELS OBJECTS franky_backend_pixels LIBS ${FRANKY_PIXEL_LIBS})
franky_add_test(test_image_position GPU TIMEOUT 90 OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS} ole32)
franky_add_test(test_upload_lock GPU TIMEOUT 90 OBJECTS franky_backend LIBS ${FRANKY_BACKEND_LIBS} ole32)
franky_add_test(test_transform GPU
  ARGS "$<TARGET_FILE:FrankyRenderer>"
  OBJECTS franky_backend
  LIBS ${FRANKY_BACKEND_LIBS} ole32)

franky_add_test(test_resize_shaders
  RUNNER resize-shaders GPU TIMEOUT 240
  DEFINES PLACEBO_TEST_PRESENT_PIXELS
  SOURCES
    "${FRANKY_SRC}/Tests/test_resize_shaders.cpp"
    "${FRANKY_SRC}/Renderer/Backend.cpp"
    "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
    "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi user32 advapi32 strmiids ole32 version)

franky_add_test(test_track_restart
  RUNNER track-restart GPU TIMEOUT 90
  DEFINES PLACEBO_TEST_PRESENT_PIXELS
  OBJECTS franky_filter_pixels
  LIBS ${FRANKY_FILTER_LIBS})
franky_add_test(test_topdown_request
  RUNNER topdown-request GPU TIMEOUT 90
  DEFINES PLACEBO_TEST_PRESENT_PIXELS
  OBJECTS franky_filter_pixels
  LIBS ${FRANKY_FILTER_LIBS})

franky_add_test(test_dv_redraw_race GPU
  SOURCES
    "${FRANKY_SRC}/Tests/test_dv_redraw_race.cpp"
  OBJECTS franky_backend
  LIBS ${FRANKY_BACKEND_LIBS} "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib" d3dcompiler ole32)
franky_add_test(test_dv_motion GPU
  SOURCES
    "${FRANKY_SRC}/Tests/test_dv_motion.cpp"
    "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} d3dcompiler d2d1 dwrite d3d11 dxgi user32 gdi32 ole32 oleaut32 advapi32 winmm uuid)
franky_add_test(test_dv_planes GPU
  LIBS ${FRANKY_PLACEBO_LIBS} "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib" d3d11 d3dcompiler)
franky_add_test(test_dv_source_probe GPU
  SOURCES
    "${FRANKY_SRC}/Tests/test_dv_source_probe.cpp"
    "${FRANKY_SRC}/DolbyVision/Processor.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
  LIBS BaseClasses ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler strmiids ole32 oleaut32 uuid winmm advapi32 user32)

franky_add_test(test_media_format RUNNER media-format
  SOURCES
    "${FRANKY_SRC}/Tests/test_media_format.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} strmiids ole32 user32 version)
franky_add_test(test_dovi_mapping
  SOURCES
    "${FRANKY_SRC}/Tests/test_dovi_mapping.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} strmiids uuid ole32 user32)
franky_add_test(test_dovi_rpu
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11)
franky_add_test(test_bluray_playlist
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler)
franky_add_test(test_bluray_layers
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler)
franky_add_test(test_enhancement_rpu
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler)
franky_add_test(test_enhancement_mel
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler)
franky_add_test(test_pixel_format
  SOURCES
    "${FRANKY_SRC}/Tests/test_pixel_format.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} strmiids ole32 user32)
franky_add_test(test_media_color
  SOURCES
    "${FRANKY_SRC}/Tests/test_media_color.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} strmiids ole32 user32)
franky_add_test(test_base_layer_sei
  LIBS ${FRANKY_PLACEBO_LIBS}
       "${FRANKY_LAV_ROOT}/lib/avformat-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avcodec-lav-63.lib"
       "${FRANKY_LAV_ROOT}/lib/avutil-lav-61.lib"
       "${FRANKY_LAV_ROOT}/lib/libdovi.lib"
       d3d11 d3dcompiler)
franky_add_test(test_dv_sample
  LIBS d3d11 ole32 strmiids uuid)
franky_add_test(test_side_data
  SOURCES
    "${FRANKY_SRC}/Tests/test_side_data.cpp"
    "${FRANKY_SRC}/Renderer/SideDataAllocator.cpp"
    "${FRANKY_SRC}/Renderer/MediaSampleSideData.cpp"
  LIBS BaseClasses strmiids ole32 oleaut32 winmm uuid user32)
franky_add_test(test_hdr_side_data
  SOURCES
    "${FRANKY_SRC}/Tests/test_hdr_side_data.cpp"
    "${FRANKY_SRC}/Renderer/MediaFormat.cpp"
    "${FRANKY_SRC}/Renderer/PixelLayout.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} strmiids ole32 user32)
franky_add_test(test_shader_cache LIBS ${FRANKY_PLACEBO_LIBS})
franky_add_test(test_statistics_order)
franky_add_test(test_source_codec LIBS strmiids)
franky_add_test(test_control_helpers LIBS user32)
franky_add_test(test_field_sample LIBS ${FRANKY_PLACEBO_LIBS} d3d11 strmiids)
franky_add_test(test_settings_bounds
  SOURCES "${FRANKY_SRC}/Tests/test_settings_bounds.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32)
franky_add_test(test_lut_parse
  SOURCES
    "${FRANKY_SRC}/Tests/test_lut_parse.cpp"
    "${FRANKY_SRC}/Renderer/ColorManagement.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS})
franky_add_test(test_settings_journal
  SOURCES "${FRANKY_SRC}/Tests/test_settings_journal.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32)
franky_add_test(test_dv_status LIBS ${FRANKY_PLACEBO_LIBS})
franky_add_test(test_image_analysis GPU
  LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi user32 gdi32)
franky_add_test(test_statistics_bitmap RUNNER statistics GPU
  LIBS ${FRANKY_PLACEBO_LIBS} user32 gdi32 d3d11 dxgi)
franky_add_test(test_native_hdr RUNNER native-hdr GPU
  LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi user32)
franky_add_test(test_rtx_scaling RUNNER rtx-scaling GPU
  LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi)
franky_add_test(test_user_shaders RUNNER user-shaders GPU SHADERS TIMEOUT 120
  LIBS ${FRANKY_PLACEBO_LIBS} d3d11 dxgi advapi32)
franky_add_test(test_dither_options RUNNER dither-options
  LIBS ${FRANKY_PLACEBO_LIBS})
franky_add_test(test_shortcuts RUNNER shortcuts
  SOURCES "${FRANKY_SRC}/Tests/test_shortcuts.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32 comdlg32 comctl32 ole32 oleaut32 gdi32)
franky_add_test(test_settings_ini RUNNER settings-ini
  SOURCES "${FRANKY_SRC}/Tests/test_settings_ini.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32)
franky_add_test(test_settings_store
  SOURCES "${FRANKY_SRC}/Tests/test_settings_store.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32)
franky_add_test(test_settings_before_playback
  SOURCES "${FRANKY_SRC}/Tests/test_settings_before_playback.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32)
franky_add_test(test_content_profiles RUNNER content-profiles
  SOURCES "${FRANKY_SRC}/Tests/test_content_profiles.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32)
franky_add_test(test_quality_presets RUNNER quality-presets
  SOURCES "${FRANKY_SRC}/Tests/test_quality_presets.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32)
franky_add_test(test_quality_benchmark RUNNER quality-benchmark GPU TIMEOUT 240
  SOURCES "${FRANKY_SRC}/Tests/test_quality_benchmark.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} advapi32 user32)
franky_add_test(test_display_profiles RUNNER display-profiles
  SOURCES "${FRANKY_SRC}/Tests/test_display_profiles.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS ${FRANKY_PLACEBO_LIBS} user32 advapi32)
franky_add_test(test_direct2d_model RUNNER direct2d-model SHADERS
  SOURCES "${FRANKY_SRC}/Tests/test_direct2d_model.cpp" "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS d2d1 dwrite comdlg32 comctl32 ${FRANKY_PLACEBO_LIBS} ole32 oleaut32 user32 gdi32 advapi32)
franky_add_test(test_d2d_ui NO_RUN
  SOURCES
    "${FRANKY_SRC}/Tests/test_d2d_ui.cpp"
    "${FRANKY_SRC}/UI/Direct2DSettingsHost.cpp"
    "${FRANKY_SRC}/Settings/Settings.cpp"
  LIBS d2d1 dwrite ${FRANKY_PLACEBO_LIBS} comdlg32 comctl32 ole32 oleaut32 user32 gdi32 advapi32 shell32 shlwapi dwmapi)
franky_add_test(test_direct2d_page RUNNER direct2d-page GPU TIMEOUT 90
  LIBS ole32 oleaut32 user32 gdi32 comctl32 uuid)

franky_add_test(test_custom_shaders RUNNER custom-shaders SHADERS
  LIBS advapi32 user32)
franky_add_test(test_diagnostic_report RUNNER diagnostic-report SHADERS
  LIBS advapi32 user32)
franky_add_test(test_windows_hdr RUNNER windows-hdr
  LIBS user32 advapi32)
franky_add_test(test_translation RUNNER translation
  LIBS advapi32 user32 dwmapi)
franky_add_test(test_choice_popup RUNNER choice-popup
  LIBS user32 gdi32)
franky_add_test(test_display_modes RUNNER display-modes
  LIBS user32 advapi32)
franky_add_test(test_registration RUNNER registration
  LIBS ole32 advapi32)
franky_add_test(test_monitor_change RUNNER monitor-change
  LIBS user32)
franky_add_test(test_resize_gesture LIBS user32)
franky_add_test(test_motion_timing RUNNER motion-timing
  LIBS user32)
franky_add_test(test_presentation_timing
  LIBS user32)
franky_add_test(test_field_order LIBS d3d11)
franky_add_test(test_stream_info LIBS ole32 strmiids)
franky_add_test(test_load_meter LIBS pdh)
franky_add_test(test_video_background LIBS user32 gdi32)
franky_add_test(test_subtitle_lifetime
  ARGS "$<TARGET_FILE:FrankyRenderer>"
  LIBS ole32 strmiids uuid)
set(FRANKY_TEST_VIDEO "" CACHE FILEPATH "Optional video file for test_paused_seek and test_file_playback")
set(FRANKY_PAUSED_SEEK_FILTERS "${FRANKY_SRC}/deps/lavfilters")
if((CMAKE_SIZEOF_VOID_P EQUAL 8) AND FRANKY_TEST_VIDEO)
  franky_add_test(test_paused_seek GPU TIMEOUT 90
    ARGS "$<TARGET_FILE:FrankyRenderer>" "${FRANKY_PAUSED_SEEK_FILTERS}" "${FRANKY_TEST_VIDEO}"
    SKIP_UNLESS "${FRANKY_PAUSED_SEEK_FILTERS}/LAVVideo.ax" "${FRANKY_TEST_VIDEO}"
    LIBS strmiids user32 ole32 oleaut32 uuid)
else()
  franky_add_test(test_paused_seek NO_RUN
    LIBS strmiids user32 ole32 oleaut32 uuid)
endif()
franky_add_test(test_black_bar_pixels)
franky_add_test(test_black_bar_patterns TIMEOUT 180)
franky_add_test(test_render_probe)
franky_add_test(test_native_registration
  ARGS "$<TARGET_FILE:FrankyRenderer>"
  LIBS ole32 advapi32 strmiids)

franky_add_test(test_file_playback NO_RUN
  LIBS strmiids ole32 oleaut32 user32 gdi32)
if((CMAKE_SIZEOF_VOID_P EQUAL 8) AND FRANKY_TEST_VIDEO)
  add_test(NAME test_file_playback
    COMMAND "${Python3_EXECUTABLE}" "${FRANKY_TEST_DRIVER}"
      --bin-dir "$<TARGET_FILE_DIR:test_file_playback>"
      --test test_file_playback
      --cwd "${CMAKE_CURRENT_SOURCE_DIR}"
      --skip-unless "${FRANKY_PAUSED_SEEK_FILTERS}/LAVVideo.ax"
      --skip-unless "${FRANKY_TEST_VIDEO}"
      -- "${FRANKY_TEST_VIDEO}"
         --dll "$<TARGET_FILE:FrankyRenderer>"
         --lav "${FRANKY_PAUSED_SEEK_FILTERS}"
         --hw dxva2
         --seconds 3)
  set_tests_properties(test_file_playback PROPERTIES
    TIMEOUT 180
    SKIP_RETURN_CODE 77
    RESOURCE_LOCK gpu
    RUN_SERIAL TRUE)
endif()
franky_add_test(test_renderer_comparison NO_RUN)
franky_add_test(test_black_bar_films NO_RUN)

add_executable(report_settings
  "${FRANKY_SRC}/Tests/report_settings.cpp"
  "${FRANKY_SRC}/Settings/Settings.cpp")
franky_compile_options(report_settings)
target_link_libraries(report_settings PRIVATE ${FRANKY_PLACEBO_LIBS} user32 advapi32 shell32 ole32)
franky_runtime_output(report_settings)
add_dependencies(report_settings FrankyRenderer)
add_dependencies(test_file_playback report_settings)
