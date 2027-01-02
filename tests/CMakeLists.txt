# Whole-plugin tests: style curves / timing, lookahead, hold, nulls, latency, channel modes, side chain, upward,
# processor stress, state, presets, the rack and its window, multiview (with the installed ST EQ AU loaded in-process) and editor snapshots.
#   StCompPluginTests [--state-compat] [--sound] [--rack] [--auto-gain] [--rack-load] [--snapshot <dir> [number ...]] [--video <dir>] [--usecases <dir> [scene ...]]
# Links the plugin's shared-code library, so it exercises the real processor.
juce_add_console_app(StCompPluginTests PRODUCT_NAME "StCompPluginTests")
target_sources(StCompPluginTests PRIVATE PluginTests.cpp PictureTests.cpp UseCases.cpp StateCompat.cpp SoundTests.cpp RackTests.cpp RackWindowTests.cpp)
target_compile_features(StCompPluginTests PRIVATE cxx_std_20)
target_link_libraries(StCompPluginTests PRIVATE STCOMP)
target_include_directories(StCompPluginTests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../Source")
target_include_directories(StCompPluginTests PRIVATE $<TARGET_PROPERTY:STCOMP,INCLUDE_DIRECTORIES>)
target_compile_definitions(StCompPluginTests PRIVATE $<TARGET_PROPERTY:STCOMP,COMPILE_DEFINITIONS> $<TARGET_PROPERTY:STCOMP,INTERFACE_COMPILE_DEFINITIONS>)

# sessions and references of released versions (see fixtures/README.md), embedded so the tool runs anywhere
file(GLOB STCOMP_STATE_FIXTURES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.gz" "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.zip")
juce_add_binary_data(StCompStateFixtures HEADER_NAME "StateFixtures.h" NAMESPACE "StateFixtures" SOURCES ${STCOMP_STATE_FIXTURES})
target_link_libraries(StCompPluginTests PRIVATE StCompStateFixtures)

if(APPLE)
    target_link_libraries(StCompPluginTests PRIVATE "-framework AudioToolbox")
endif()
