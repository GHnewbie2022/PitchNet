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
    MetronomeTests.cpp
    AraTempoMapTests.cpp
    BreathSibilanceTests.cpp
    FormantShiftTests.cpp
    HostSyncTempoTests.cpp
    KeyFinderTests.cpp
    KindStretchTests.cpp
    StretchFillTests.cpp
    StretchConsistencyTests.cpp
    MidiReferenceTests.cpp
    MixdownTests.cpp
    OutputLimiterTests.cpp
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
    PsolaSynthesizerTests.cpp
    HighsCrossoverTests.cpp
    PitchlessBandsTests.cpp
    TimecodeTests.cpp
    ToneMatchTests.cpp
    StreamResamplerTests.cpp
    RequantizeTests.cpp
    FryDetectorTests.cpp
    FryNoteCutsTests.cpp
    RenderMarksTests.cpp
    RubberBandShiftTests.cpp
    SessionSaveTests.cpp
    SessionTests.cpp
    SongKeyTests.cpp
    SoundHistoryTests.cpp
    AccompanimentPickTests.cpp
    DropSortTests.cpp
    EditPreferencesTests.cpp
    TailPadTests.cpp
    TiltPivotTests.cpp
    TimelineCoordinateTests.cpp
    UndoNoteRefTests.cpp
    SourceAudioTests.cpp
    SpliceAlignmentTests.cpp
    HandoverCheckTests.cpp
    HandoverPartialsTests.cpp
    GapPitchTests.cpp
    PlayedMelTests.cpp
    BurstKeepTests.cpp
    RenderReachTests.cpp
    ResetSpansTests.cpp
    BlockResamplerTests.cpp
    VisualWaveformEnvelopeTests.cpp
    PlayheadClockTests.cpp
    BasePitchCurveTests.cpp
    NoteNeighboursTests.cpp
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

# Recordings some tests run on (tests/data).
target_compile_definitions(StretchFillTests PRIVATE PITCHNET_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")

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

add_executable(SavedFloatsTests SavedFloatsTests.cpp)
target_link_libraries(SavedFloatsTests PRIVATE pitchnet_ui)
target_compile_features(SavedFloatsTests PRIVATE cxx_std_17)
add_test(NAME SavedFloatsTests COMMAND SavedFloatsTests)

add_executable(HeldAuditionTests HeldAuditionTests.cpp)
target_link_libraries(HeldAuditionTests PRIVATE pitchnet_ui)
target_compile_features(HeldAuditionTests PRIVATE cxx_std_17)
add_test(NAME HeldAuditionTests COMMAND HeldAuditionTests)

add_executable(AuditionShapeTests AuditionShapeTests.cpp)
target_link_libraries(AuditionShapeTests PRIVATE pitchnet_ui)
target_compile_features(AuditionShapeTests PRIVATE cxx_std_17)
add_test(NAME AuditionShapeTests COMMAND AuditionShapeTests)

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

add_executable(ThemeTests ThemeTests.cpp)
target_link_libraries(ThemeTests PRIVATE pitchnet_ui)
target_compile_features(ThemeTests PRIVATE cxx_std_17)
add_test(NAME ThemeTests COMMAND ThemeTests)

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

add_executable(PaintCullingTests PaintCullingTests.cpp)
target_link_libraries(PaintCullingTests PRIVATE pitchnet_ui)
target_compile_features(PaintCullingTests PRIVATE cxx_std_17)
add_test(NAME PaintCullingTests COMMAND PaintCullingTests)

add_executable(LayerStripTests LayerStripTests.cpp)
target_link_libraries(LayerStripTests PRIVATE pitchnet_ui)
target_compile_features(LayerStripTests PRIVATE cxx_std_17)
add_test(NAME LayerStripTests COMMAND LayerStripTests)

add_executable(BodyImageCacheTests BodyImageCacheTests.cpp)
target_link_libraries(BodyImageCacheTests PRIVATE pitchnet_ui)
target_compile_features(BodyImageCacheTests PRIVATE cxx_std_17)
add_test(NAME BodyImageCacheTests COMMAND BodyImageCacheTests)

add_executable(BodyLayerTests BodyLayerTests.cpp)
target_link_libraries(BodyLayerTests PRIVATE pitchnet_ui)
target_compile_features(BodyLayerTests PRIVATE cxx_std_17)
add_test(NAME BodyLayerTests COMMAND BodyLayerTests)

add_executable(SharedSumsTests SharedSumsTests.cpp)
target_link_libraries(SharedSumsTests PRIVATE pitchnet_ui)
target_compile_features(SharedSumsTests PRIVATE cxx_std_17)
add_test(NAME SharedSumsTests COMMAND SharedSumsTests)

add_executable(FrameMonitorTests FrameMonitorTests.cpp)
target_link_libraries(FrameMonitorTests PRIVATE pitchnet_ui)
target_compile_features(FrameMonitorTests PRIVATE cxx_std_17)
add_test(NAME FrameMonitorTests COMMAND FrameMonitorTests)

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

add_executable(LanguageTests LanguageTests.cpp)
target_link_libraries(LanguageTests PRIVATE pitchnet_ui)
target_compile_features(LanguageTests PRIVATE cxx_std_17)
add_test(NAME LanguageTests COMMAND LanguageTests)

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

add_executable(QuantizePitchDialogTests QuantizePitchDialogTests.cpp)
target_link_libraries(QuantizePitchDialogTests PRIVATE pitchnet_ui)
target_compile_features(QuantizePitchDialogTests PRIVATE cxx_std_17)
add_test(NAME QuantizePitchDialogTests COMMAND QuantizePitchDialogTests)

# The render's bar: its shares, its pace, and when it goes (needs the UI).
add_executable(RenderProgressTests RenderProgressTests.cpp)
target_link_libraries(RenderProgressTests PRIVATE pitchnet_ui)
target_compile_features(RenderProgressTests PRIVATE cxx_std_17)
add_test(NAME RenderProgressTests COMMAND RenderProgressTests)
