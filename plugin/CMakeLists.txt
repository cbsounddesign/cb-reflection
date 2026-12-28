# CB Reflection 2 – plugin and app (JUCE). The DSP lives in ../core and has no JUCE dependency.
set(JUCE_LOCAL ${CMAKE_SOURCE_DIR}/third_party/JUCE)
if(EXISTS ${JUCE_LOCAL}/CMakeLists.txt)
  add_subdirectory(${JUCE_LOCAL} ${CMAKE_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)
else()
  include(FetchContent)
  FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.8 GIT_SHALLOW ON)
  FetchContent_MakeAvailable(JUCE)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(CBR_FORMATS Standalone AUv3)
elseif(APPLE)
  set(CBR_FORMATS AU VST3 Standalone)
elseif(UNIX)
  set(CBR_FORMATS VST3 LV2 Standalone)
else()
  set(CBR_FORMATS VST3 Standalone)
endif()

# Identity: fix once, never change (hosts would see a different plugin).
juce_add_plugin(CBReflection
  PRODUCT_NAME "CB Reflection 2"
  COMPANY_NAME "CB Sounddesign"
  BUNDLE_ID "de.cbsound.cbreflection2"
  PLUGIN_MANUFACTURER_CODE Cbsd
  PLUGIN_CODE Cbr2
  FORMATS ${CBR_FORMATS}
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  COPY_PLUGIN_AFTER_BUILD FALSE
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "CB Reflection records the measurement sweep to capture the impulse response of a room."
  FILE_SHARING_ENABLED TRUE
  DOCUMENT_BROWSER_ENABLED TRUE
  IPAD_SCREEN_ORIENTATIONS UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight
  REQUIRES_FULL_SCREEN FALSE
  LV2URI "https://cbsound.de/plugins/cb-reflection-2"
  VST3_CATEGORIES Fx Reverb
  AU_MAIN_TYPE kAudioUnitType_Effect)

juce_add_binary_data(CBReflectionData SOURCES
  assets/Oswald.ttf assets/SpaceMono-Regular.ttf assets/SpaceMono-Bold.ttf assets/mit_kemar.cbhrtf)
set_target_properties(CBReflectionData PROPERTIES POSITION_INDEPENDENT_CODE ON)

file(GLOB CBR_PLUGIN_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp)
target_sources(CBReflection PRIVATE ${CBR_PLUGIN_SOURCES})
target_compile_definitions(CBReflection PUBLIC
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_MODAL_LOOPS_PERMITTED=0 JUCE_STRICT_REFCOUNTEDPOINTER=1)
target_link_libraries(CBReflection
  PRIVATE cbr2 CBReflectionData juce::juce_audio_utils juce::juce_audio_devices
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

# Headless screenshot / smoke-test tool: renders every page of the editor to PNG files.
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  juce_add_gui_app(cbr-screenshots PRODUCT_NAME "cbr-screenshots")
  target_sources(cbr-screenshots PRIVATE tools/Screenshots.cpp)
  target_compile_definitions(cbr-screenshots PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
  target_link_libraries(cbr-screenshots PRIVATE CBReflection cbr2 CBReflectionData juce::juce_audio_utils)
endif()

# End-to-end processor test without a host (audio path, session, automation, loopback measurement).
if(NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  juce_add_console_app(cbr-plugin-test PRODUCT_NAME "cbr-plugin-test")
  target_sources(cbr-plugin-test PRIVATE tools/PluginTest.cpp)
  target_compile_definitions(cbr-plugin-test PRIVATE JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
  target_link_libraries(cbr-plugin-test PRIVATE CBReflection cbr2 CBReflectionData juce::juce_audio_utils)
endif()
