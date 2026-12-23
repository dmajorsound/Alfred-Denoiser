cmake_minimum_required(VERSION 3.22)

project(Alfred VERSION 0.56.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "Minimum macOS version")

option(ALFRED_CLAP "Build the CLAP format as well (clap-juce-extensions)" ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 9.0.6
    GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

if(ALFRED_CLAP)
    FetchContent_Declare(clap-juce-extensions
        GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
        GIT_TAG 3837f4a6ed2ab0ba46aba69ae5b7041c7c64ce74
        GIT_SUBMODULES_RECURSE ON)
    FetchContent_MakeAvailable(clap-juce-extensions)
endif()

set(ALFRED_FORMATS VST3)
if(APPLE)
    list(APPEND ALFRED_FORMATS AU)
endif()

# The sound engine and the interface: used by the plug-in and by the headless interface test
set(ALFRED_DSP_SOURCES
    src/dsp/AlfredDsp.cpp
    src/dsp/AlfredDspFrame.cpp
    src/dsp/EnhanceCurve.cpp
    src/dsp/RoomFilter.cpp
    src/core/fft.c)
set(ALFRED_UI_SOURCES
    src/ui/AlfredView.cpp
    src/ui/AlfredViewControls.cpp
    src/ui/AlfredViewFooter.cpp
    src/ui/AlfredViewInput.cpp
    src/ui/AlfredViewPanels.cpp
    src/ui/AlfredViewParts.cpp
    src/ui/AlfredViewSpectrum.cpp
    src/ui/Canvas.cpp)

juce_add_plugin(Alfred
    PRODUCT_NAME "Alfred"
    COMPANY_NAME "dmajorsound"
    COMPANY_WEBSITE "https://dmajorsound.com"
    BUNDLE_ID "com.dmajorsound.alfred"
    PLUGIN_MANUFACTURER_CODE Dmjs
    PLUGIN_CODE Alfd
    DESCRIPTION "A simple Denoiser at your Service"
    FORMATS ${ALFRED_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Restoration
    AU_MAIN_TYPE kAudioUnitType_Effect)

target_sources(Alfred PRIVATE
    src/plugin/PluginProcessor.cpp
    src/plugin/PluginEditor.cpp
    src/plugin/ErrorLogProcess.cpp
    src/neural/DfnVoice.cpp
    ${ALFRED_DSP_SOURCES}
    ${ALFRED_UI_SOURCES})

target_include_directories(Alfred PRIVATE src/core src/plugin)

target_compile_definitions(Alfred PUBLIC
    WDL_FFT_REALSIZE=8
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

# The sound engine's arithmetic must stay exactly as written (no fused multiply-add): the same render on every
# machine and in every version, to the last bit.
# Why (2026-11-23, 0.27; kept in the 0.51 rewrite): it keeps renders bit-identical to the original JSFX, and lets the
# CI job "Sound engine unchanged" prove that a code change did not change the sound.
if(MSVC)
    set_source_files_properties(${ALFRED_DSP_SOURCES} PROPERTIES COMPILE_OPTIONS "/fp:precise")
else()
    set_source_files_properties(${ALFRED_DSP_SOURCES} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# The interface's fonts, built into the plug-in so the text looks and measures the same on macOS and Windows:
# Mulish (regular, semibold) and Red Hat Mono (medium), both SIL Open Font License 1.1
juce_add_binary_data(AlfredFonts SOURCES
    resources/fonts/Mulish-Regular.ttf
    resources/fonts/Mulish-SemiBold.ttf
    resources/fonts/RedHatMono-Medium.ttf)

target_link_libraries(Alfred
    PRIVATE
        AlfredFonts
        juce::juce_audio_processors
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(ALFRED_CLAP)
    clap_juce_extensions_plugin(TARGET Alfred
        CLAP_ID "com.dmajorsound.alfred"
        CLAP_FEATURES audio-effect restoration stereo mono)
endif()

# ---- tests (Linux/macOS, not needed for the plug-in): headless interface rendering
option(ALFRED_TESTS "Build the headless interface test" OFF)
if(ALFRED_TESTS)
    juce_add_console_app(AlfredGfxTest PRODUCT_NAME "AlfredGfxTest")
    target_sources(AlfredGfxTest PRIVATE tests/gfxtest.cpp ${ALFRED_DSP_SOURCES} ${ALFRED_UI_SOURCES})
    target_include_directories(AlfredGfxTest PRIVATE src/core)
    target_compile_definitions(AlfredGfxTest PRIVATE WDL_FFT_REALSIZE=8 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(AlfredGfxTest PRIVATE AlfredFonts juce::juce_graphics juce::juce_recommended_config_flags)

    # the error log on its own: its file, the crash markers, seen / unseen, and the report without names
    juce_add_console_app(AlfredLogTest PRODUCT_NAME "AlfredLogTest")
    target_sources(AlfredLogTest PRIVATE tests/logtest.cpp src/plugin/ErrorLogProcess.cpp)
    target_include_directories(AlfredLogTest PRIVATE src/plugin)
    target_compile_definitions(AlfredLogTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(AlfredLogTest PRIVATE juce::juce_core juce::juce_recommended_config_flags)
endif()

# ---- the update download, tested by the GitHub build on macOS and Windows before anything is published:
# a small program that fetches a released installer with the plug-in's own download code
option(ALFRED_UPDATE_TEST "Build the update download test" OFF)
if(ALFRED_UPDATE_TEST)
    juce_add_console_app(AlfredUpdateTest PRODUCT_NAME "AlfredUpdateTest")
    target_sources(AlfredUpdateTest PRIVATE tests/update_download.cpp)
    target_include_directories(AlfredUpdateTest PRIVATE src/plugin)
    target_compile_definitions(AlfredUpdateTest PRIVATE JucePlugin_VersionString="${PROJECT_VERSION}" JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(AlfredUpdateTest PRIVATE juce::juce_core juce::juce_data_structures juce::juce_recommended_config_flags)
endif()
