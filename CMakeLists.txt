cmake_minimum_required(VERSION 3.22)

project(JuceDAW VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ----------------------------------------------------------------------------
# JUCE: use a local checkout if JUCE_DIR is given, otherwise download it.
# ----------------------------------------------------------------------------
include(FetchContent)

set(JUCE_DIR "" CACHE PATH "Path to a local JUCE checkout (leave empty to download JUCE 8.0.9)")

if(JUCE_DIR)
    add_subdirectory(${JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.9
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# ----------------------------------------------------------------------------
# Linux audio back-ends: enable ALSA / JACK only when their headers exist, so
# the project still builds (without live audio I/O) on a bare system.
# ----------------------------------------------------------------------------
set(DAW_ALSA 0)
set(DAW_JACK 0)
if(UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(DAW_ALSA_PC QUIET alsa)
    pkg_check_modules(DAW_JACK_PC QUIET jack)
    if(DAW_ALSA_PC_FOUND)
        set(DAW_ALSA 1)
    else()
        message(WARNING "ALSA development headers not found (install libasound2-dev). "
                        "JuceDAW will build, but without ALSA audio/MIDI devices.")
    endif()
    if(DAW_JACK_PC_FOUND)
        set(DAW_JACK 1)
    endif()
endif()

# ----------------------------------------------------------------------------
# Optional SDKs
#   Ableton Link (tempo / phase / start-stop sync over the network). Link is dual
#   licensed GPLv2+ or proprietary: building with it makes the binary GPL unless you
#   hold an Ableton licence, so it is opt-in.  -DJUCEDAW_WITH_LINK=ON  [-DLINK_DIR=...]
#   ASIO (Windows): point ASIO_SDK_DIR at Steinberg's ASIO SDK to enable the driver type.
# ----------------------------------------------------------------------------
option(JUCEDAW_WITH_LINK "Build with Ableton Link (downloads the Link SDK; GPLv2 unless licensed)" OFF)
set(LINK_DIR "" CACHE PATH "Path to a local Ableton Link checkout (with modules/asio-standalone)")
if(JUCEDAW_WITH_LINK)
    if(NOT LINK_DIR)
        FetchContent_Declare(abletonlink
            GIT_REPOSITORY https://github.com/Ableton/link.git
            GIT_TAG        Link-3.1.2
            GIT_SHALLOW    TRUE
            GIT_SUBMODULES modules/asio-standalone
            SOURCE_SUBDIR  do-not-build)     # only the headers are needed
        FetchContent_MakeAvailable(abletonlink)
        set(LINK_DIR ${abletonlink_SOURCE_DIR})
    endif()
    include(${LINK_DIR}/AbletonLinkConfig.cmake)
endif()

#   CLAP (MIT licensed, header only): on by default; set CLAP_DIR to use a local copy.
option(JUCEDAW_WITH_CLAP "Host CLAP plugins (downloads the CLAP headers)" ON)
set(CLAP_DIR "" CACHE PATH "Path to a local CLAP SDK checkout (the folder containing include/clap)")
if(JUCEDAW_WITH_CLAP AND NOT CLAP_DIR)
    FetchContent_Declare(clap
        GIT_REPOSITORY https://github.com/free-audio/clap.git
        GIT_TAG        1.2.2
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  do-not-build)
    FetchContent_MakeAvailable(clap)
    set(CLAP_DIR ${clap_SOURCE_DIR})
endif()

set(ASIO_SDK_DIR "" CACHE PATH "Windows only: Steinberg ASIO SDK folder (enables ASIO devices)")

juce_add_gui_app(JuceDAW
    PRODUCT_NAME "JuceDAW"
    COMPANY_NAME "JuceDAW"
    BUNDLE_ID    "com.juce.daw")

target_sources(JuceDAW PRIVATE
    Source/Main.cpp
    Source/Asset.cpp
    Source/Model.cpp
    Source/Daw.cpp
    Source/AudioEngine.cpp
    Source/PluginHost.cpp
    Source/MainComponent.cpp
    Source/UI/ArrangementView.cpp
    Source/UI/PianoRoll.cpp
    Source/UI/MixerView.cpp
    Source/UI/DevicePanel.cpp
    Source/UI/TransportBar.cpp
    Source/UI/Panels.cpp
    Source/UI/SessionView.cpp
    Source/UI/ScoreView.cpp
    Source/UI/VideoView.cpp
    Source/Video.cpp
    Source/ControlSurface.cpp
    Source/ClapHost.cpp
    Source/PluginSandbox.cpp
    Source/Collaboration.cpp
    Source/Notation.cpp
    Source/DemoDriver.cpp
    Source/SelfTest.cpp)

target_include_directories(JuceDAW PRIVATE Source)

target_compile_definitions(JuceDAW PRIVATE
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:JuceDAW,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:JuceDAW,JUCE_VERSION>"
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_USE_LAME_AUDIO_FORMAT=1
    JUCE_PLUGINHOST_AU=$<BOOL:${APPLE}>
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_ALSA=${DAW_ALSA}
    JUCE_JACK=${DAW_JACK}
    JUCEDAW_HAS_LINK=$<BOOL:${JUCEDAW_WITH_LINK}>)

if(JUCEDAW_WITH_LINK)
    target_link_libraries(JuceDAW PRIVATE Ableton::Link)
endif()

if(JUCEDAW_WITH_CLAP)
    target_include_directories(JuceDAW SYSTEM PRIVATE ${CLAP_DIR}/include)
    target_compile_definitions(JuceDAW PRIVATE JUCEDAW_HAS_CLAP=1)

    # small CLAP plugin used by the self-test to exercise the host
    add_library(JuceDAWTestClap MODULE tests/clap_test_plugin.cpp)
    target_include_directories(JuceDAWTestClap SYSTEM PRIVATE ${CLAP_DIR}/include)
    set_target_properties(JuceDAWTestClap PROPERTIES
        PREFIX "" SUFFIX ".clap" OUTPUT_NAME "JuceDAWTest"
        CXX_VISIBILITY_PRESET hidden
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/JuceDAW_artefacts/$<CONFIG>")
    add_dependencies(JuceDAW JuceDAWTestClap)
else()
    target_compile_definitions(JuceDAW PRIVATE JUCEDAW_HAS_CLAP=0)
endif()

if(WIN32 AND ASIO_SDK_DIR)
    target_include_directories(JuceDAW PRIVATE ${ASIO_SDK_DIR}/common)
    target_compile_definitions(JuceDAW PRIVATE JUCE_ASIO=1)
endif()

target_link_libraries(JuceDAW
    PRIVATE
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_dsp
        juce::juce_javascript
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

enable_testing()
add_test(NAME selftest COMMAND JuceDAW --selftest)
