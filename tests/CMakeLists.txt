# Unit tests.
#
# Each test is a standalone executable with its own main(), matching the style
# the files were already written in. They link pitchnet_core, which exposes the
# JUCE modules PUBLIC, so a test gets every include path it needs by linking
# that one target.
#
# Built only when PITCHNET_BUILD_TESTS=ON, so a normal build and CI are
# unaffected:
#
#   cmake -B build -DPITCHNET_BUILD_TESTS=ON
#   cmake --build build
#   ctest --test-dir build --output-on-failure

set(PITCHNET_TEST_SOURCES
    AnalysisParallelTests.cpp
    AudioEngineLayerTests.cpp
    AudioEngineSwapTests.cpp
    AudioEngineLoopTests.cpp
    AraRegionMergeTests.cpp
    AraRegionSliceTests.cpp
    AraTempoMapTests.cpp
    BreathSibilanceTests.cpp
    FormantShiftTests.cpp
    HostSyncTempoTests.cpp
    KeyFinderTests.cpp
    KindStretchTests.cpp
    MidiReferenceTests.cpp
    MixdownTests.cpp
    NoteGainCurveTests.cpp
    NonAraLifecycleTests.cpp
    OriginalWaveformRestoreTests.cpp
    PitchShaperTests.cpp
    PitchDriftTests.cpp
    PitchEnsembleTests.cpp
    PluginStateArchiveTests.cpp
    ProjectModificationRangeTests.cpp
    RecordingChangeTests.cpp
    ReferenceAudioTests.cpp
    HighBandRestoreTests.cpp
    FryDetectorTests.cpp
    FryNoteCutsTests.cpp
    RenderMarksTests.cpp
    RubberBandShiftTests.cpp
    SessionSaveTests.cpp
    SessionTests.cpp
    SongKeyTests.cpp
    AccompanimentPickTests.cpp
    DropSortTests.cpp
    TailPadTests.cpp
    TiltPivotTests.cpp
    TimelineCoordinateTests.cpp
    UndoNoteRefTests.cpp
    SourceAudioTests.cpp
    SpliceAlignmentTests.cpp
    VisualWaveformEnvelopeTests.cpp
    WarpLayerTests.cpp
    WizardModelTests.cpp)

foreach(test_source IN LISTS PITCHNET_TEST_SOURCES)
    get_filename_component(test_name ${test_source} NAME_WE)

    add_executable(${test_name} ${test_source})
    target_link_libraries(${test_name} PRIVATE pitchnet_core)
    target_compile_features(${test_name} PRIVATE cxx_std_17)

    # The tests assert on results rather than returning a failure code, so a
    # failed assertion aborts the process and CTest sees a non-zero exit.
    add_test(NAME ${test_name} COMMAND ${test_name})

    # NOTE: assert() compiles to nothing under NDEBUG, which release
    # configurations set - so a test written with bare assert() passes
    # vacuously there. Undefining NDEBUG for the target is not the fix: it
    # changes the compile flags for every JUCE source the target pulls in,
    # forcing a full rebuild of JUCE per test. Tests should use a check macro
    # that does not depend on NDEBUG instead; see TestAssert.h.
endforeach()

# The capture state machine belongs to the plug-in rather than pitchnet_core.
target_sources(NonAraLifecycleTests PRIVATE
    ../Source/Plugin/NonAraCaptureController.cpp)

# Polyphonic note editing (Source/Audio/Polyphonic). The engine has no
# JUCE dependency; the test links pitchnet_core like the others because the
# sources are compiled into it. tools/polyphonic/CMakeLists.txt builds the same
# test without JUCE.
add_executable(PolyphonicTests PolyphonicTests.cpp)
target_link_libraries(PolyphonicTests PRIVATE pitchnet_core)
target_compile_features(PolyphonicTests PRIVATE cxx_std_17)
add_test(NAME PolyphonicTests COMMAND PolyphonicTests)

add_executable(BasicPitchEvidenceTests BasicPitchEvidenceTests.cpp)
target_link_libraries(BasicPitchEvidenceTests PRIVATE pitchnet_core)
target_compile_features(BasicPitchEvidenceTests PRIVATE cxx_std_17)
add_test(NAME BasicPitchEvidenceTests COMMAND BasicPitchEvidenceTests)

add_executable(PitchMacroScopeTests PitchMacroScopeTests.cpp)
target_link_libraries(PitchMacroScopeTests PRIVATE pitchnet_core)
target_compile_features(PitchMacroScopeTests PRIVATE cxx_std_17)
add_test(NAME PitchMacroScopeTests COMMAND PitchMacroScopeTests)

add_executable(TrackUndoTests TrackUndoTests.cpp)
target_link_libraries(TrackUndoTests PRIVATE pitchnet_core)
target_compile_features(TrackUndoTests PRIVATE cxx_std_17)
add_test(NAME TrackUndoTests COMMAND TrackUndoTests)

add_executable(TrackGestureTests TrackGestureTests.cpp)
target_link_libraries(TrackGestureTests PRIVATE pitchnet_ui)
target_compile_features(TrackGestureTests PRIVATE cxx_std_17)
add_test(NAME TrackGestureTests COMMAND TrackGestureTests)

add_executable(KeptRangeTests KeptRangeTests.cpp)
target_link_libraries(KeptRangeTests PRIVATE pitchnet_ui)
target_compile_features(KeptRangeTests PRIVATE cxx_std_17)
add_test(NAME KeptRangeTests COMMAND KeptRangeTests)

add_executable(MixerPanelTests MixerPanelTests.cpp)
target_link_libraries(MixerPanelTests PRIVATE pitchnet_ui)
target_compile_features(MixerPanelTests PRIVATE cxx_std_17)
add_test(NAME MixerPanelTests COMMAND MixerPanelTests)

add_executable(TrackDropTests TrackDropTests.cpp)
target_link_libraries(TrackDropTests PRIVATE pitchnet_ui)
target_compile_features(TrackDropTests PRIVATE cxx_std_17)
add_test(NAME TrackDropTests COMMAND TrackDropTests)

add_executable(UiScaleTests UiScaleTests.cpp)
target_link_libraries(UiScaleTests PRIVATE pitchnet_ui)
target_compile_features(UiScaleTests PRIVATE cxx_std_17)
add_test(NAME UiScaleTests COMMAND UiScaleTests)

add_executable(ExportTests ExportTests.cpp)
target_link_libraries(ExportTests PRIVATE pitchnet_ui)
target_compile_features(ExportTests PRIVATE cxx_std_17)
add_test(NAME ExportTests COMMAND ExportTests)

add_executable(GlobalUndoTests GlobalUndoTests.cpp)
target_link_libraries(GlobalUndoTests PRIVATE pitchnet_ui)
target_compile_features(GlobalUndoTests PRIVATE cxx_std_17)
add_test(NAME GlobalUndoTests COMMAND GlobalUndoTests)

add_executable(SongSettingsTests SongSettingsTests.cpp)
target_link_libraries(SongSettingsTests PRIVATE pitchnet_ui)
target_compile_features(SongSettingsTests PRIVATE cxx_std_17)
add_test(NAME SongSettingsTests COMMAND SongSettingsTests)

add_executable(PinnedLeadTests PinnedLeadTests.cpp)
target_link_libraries(PinnedLeadTests PRIVATE pitchnet_ui)
target_compile_features(PinnedLeadTests PRIVATE cxx_std_17)
add_test(NAME PinnedLeadTests COMMAND PinnedLeadTests)

add_executable(LocatorTests LocatorTests.cpp)
target_link_libraries(LocatorTests PRIVATE pitchnet_ui)
target_compile_features(LocatorTests PRIVATE cxx_std_17)
add_test(NAME LocatorTests COMMAND LocatorTests)

add_executable(LeadTracksTests LeadTracksTests.cpp)
target_link_libraries(LeadTracksTests PRIVATE pitchnet_ui)
target_compile_features(LeadTracksTests PRIVATE cxx_std_17)
add_test(NAME LeadTracksTests COMMAND LeadTracksTests)

add_executable(SessionMixerTests SessionMixerTests.cpp)
target_link_libraries(SessionMixerTests PRIVATE pitchnet_ui)
target_compile_features(SessionMixerTests PRIVATE cxx_std_17)
add_test(NAME SessionMixerTests COMMAND SessionMixerTests)

add_executable(WizardOverlayTests WizardOverlayTests.cpp)
target_link_libraries(WizardOverlayTests PRIVATE pitchnet_ui)
target_compile_features(WizardOverlayTests PRIVATE cxx_std_17)
add_test(NAME WizardOverlayTests COMMAND WizardOverlayTests)

add_executable(StemPreviewTests StemPreviewTests.cpp)
target_link_libraries(StemPreviewTests PRIVATE pitchnet_ui)
target_compile_features(StemPreviewTests PRIVATE cxx_std_17)
add_test(NAME StemPreviewTests COMMAND StemPreviewTests)

add_executable(KeyFlagGestureTests KeyFlagGestureTests.cpp)
target_link_libraries(KeyFlagGestureTests PRIVATE pitchnet_ui)
target_compile_features(KeyFlagGestureTests PRIVATE cxx_std_17)
add_test(NAME KeyFlagGestureTests COMMAND KeyFlagGestureTests)

add_executable(KeyChangeTests KeyChangeTests.cpp)
target_link_libraries(KeyChangeTests PRIVATE pitchnet_ui)
target_compile_features(KeyChangeTests PRIVATE cxx_std_17)
add_test(NAME KeyChangeTests COMMAND KeyChangeTests)

add_executable(PitchMacroRenderTests PitchMacroRenderTests.cpp)
target_link_libraries(PitchMacroRenderTests PRIVATE pitchnet_ui)
target_compile_features(PitchMacroRenderTests PRIVATE cxx_std_17)
add_test(NAME PitchMacroRenderTests COMMAND PitchMacroRenderTests)

add_executable(TooltipTests TooltipTests.cpp)
target_link_libraries(TooltipTests PRIVATE pitchnet_ui)
target_compile_features(TooltipTests PRIVATE cxx_std_17)
add_test(NAME TooltipTests COMMAND TooltipTests)

# Offline warp-layer render check (not a CTest test): PitchNet's own analysis
# and synthesis on a file, written to WAV. See tools/warp_render/WarpRender.cpp.
add_executable(WarpRender ../tools/warp_render/WarpRender.cpp)
target_link_libraries(WarpRender PRIVATE pitchnet_core pitchnet_ui)
target_compile_features(WarpRender PRIVATE cxx_std_17)
if(APPLE)
    # OnnxRuntime::initialise() loads <executable>/../Frameworks/libonnxruntime.dylib.
    add_custom_command(TARGET WarpRender POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/Frameworks"
        COMMAND ${CMAKE_COMMAND} -E create_symlink "${ONNXRUNTIME_LIBRARY}"
                "${CMAKE_BINARY_DIR}/Frameworks/libonnxruntime.dylib")
endif()
