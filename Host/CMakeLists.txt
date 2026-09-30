# lyricVST / audioLAB inside other hosts' own viewers: After Effects (effect
# plug-in) and DaVinci Resolve (OpenFX). Both render through one headless core
# (Core/) that reuses the plug-ins' renderer, so a look is the same everywhere.
#
#   cmake -B build -DLYRICVST_BUILD_HOST_PLUGINS=ON [-DAE_SDK_DIR=...] [-DOFX_HEADERS_DIR=...]
#
# See Host/README.md.

# The renderer and project reader, as a library without any host SDK.
function(lyricvst_host_core target edition_target)
    # An INTERFACE library, like JUCE's own modules: its sources compile into
    # whatever links it (a host plug-in, a test), together with that target's
    # single copy of the JUCE modules and the edition's renderer library.
    add_library(${target} INTERFACE)
    target_sources(${target} INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/Core/HostApi.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/Core/HostSession.cpp)
    target_include_directories(${target} INTERFACE ${FFMPEG_ALL_INCLUDE_DIRS})
    target_link_libraries(${target} INTERFACE ${edition_target}
        juce::juce_audio_utils
        juce::juce_audio_processors
        juce::juce_gui_extra
        juce::juce_dsp)
    target_compile_definitions(${target} INTERFACE JUCE_MODAL_LOOPS_PERMITTED=1)
    target_compile_features(${target} INTERFACE cxx_std_20)
endfunction()

lyricvst_host_core(LyricVSTHostCore LyricVST)
if(LYRICVST_BUILD_AUDIOLAB)
    lyricvst_host_core(AudioLabHostCore AudioLab)
endif()

if(LYRICVST_BUILD_TESTS)
    enable_testing()
    foreach(edition LyricVST AudioLab)
        if(TARGET ${edition}HostCore)
            add_executable(${edition}HostChecks Tests/HostChecks.cpp)
            target_include_directories(${edition}HostChecks PRIVATE ${FFMPEG_ALL_INCLUDE_DIRS})
            target_link_libraries(${edition}HostChecks PRIVATE ${edition}HostCore ${FFMPEG_LIBS})
            add_test(NAME ${edition}HostChecks COMMAND ${edition}HostChecks)
            set_tests_properties(${edition}HostChecks PROPERTIES TIMEOUT 240)
        endif()
    endforeach()
endif()

# --- DaVinci Resolve (and any OpenFX host) ---------------------------------------------------
# OpenFX headers and the OpenFX Support library (BSD), fetched unless a copy is
# given: -DOFX_DIR=/path/to/openfx (a checkout of AcademySoftwareFoundation/openfx).
if(NOT OFX_DIR)
    include(FetchContent)
    FetchContent_Declare(openfx
        GIT_REPOSITORY https://github.com/AcademySoftwareFoundation/openfx.git
        GIT_TAG OFX_Release_1_4_TAG)
    FetchContent_MakeAvailable(openfx)
    set(OFX_DIR ${openfx_SOURCE_DIR})
endif()

if(EXISTS ${OFX_DIR}/Support/Library/ofxsImageEffect.cpp)
    file(GLOB OFX_SUPPORT_SOURCES ${OFX_DIR}/Support/Library/*.cpp)
    # Object libraries, so the module holds OfxGetPlugin / OfxGetNumberOfPlugins
    # (an archive would drop them: nothing references them).
    add_library(LyricVSTOfxSupport OBJECT ${OFX_SUPPORT_SOURCES})
    add_library(LyricVSTOfxPlugin OBJECT OpenFX/LyricVstOfx.cpp)
    foreach(object_library LyricVSTOfxSupport LyricVSTOfxPlugin)
        target_include_directories(${object_library} PRIVATE
            ${OFX_DIR}/include ${OFX_DIR}/Support/include ${OFX_DIR}/Support/Library
            ${CMAKE_CURRENT_SOURCE_DIR})
        # The Support library's headers predate C++17 (dynamic exception specs).
        set_target_properties(${object_library} PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON
                              POSITION_INDEPENDENT_CODE ON)
    endforeach()
    target_compile_options(LyricVSTOfxSupport PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>)

    if(WIN32)
        set(OFX_ARCH_DIR Win64)
    elseif(APPLE)
        set(OFX_ARCH_DIR MacOS)
    else()
        set(OFX_ARCH_DIR Linux-x86-64)
    endif()

    # A .ofx.bundle per product: <name>.ofx.bundle/Contents/<arch>/<name>.ofx
    function(lyricvst_ofx_plugin name core)
        add_library(${name}Ofx MODULE
            $<TARGET_OBJECTS:LyricVSTOfxSupport> $<TARGET_OBJECTS:LyricVSTOfxPlugin>)
        target_link_libraries(${name}Ofx PRIVATE ${core} ${FFMPEG_LIBS})
        target_compile_features(${name}Ofx PRIVATE cxx_std_20)
        set_target_properties(${name}Ofx PROPERTIES
            PREFIX "" SUFFIX ".ofx" OUTPUT_NAME ${name}
            LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/OFX/${name}.ofx.bundle/Contents/${OFX_ARCH_DIR}
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/OFX/${name}.ofx.bundle/Contents/${OFX_ARCH_DIR})
        # Only the two OpenFX entry points leave the module: a host must never
        # resolve JUCE symbols against another plug-in's copy.
        if(APPLE)
            target_link_options(${name}Ofx PRIVATE -Wl,-exported_symbols_list,${OFX_DIR}/Support/include/osxSymbols)
            configure_file(${CMAKE_CURRENT_SOURCE_DIR}/OpenFX/Info.plist.in
                           ${CMAKE_BINARY_DIR}/OFX/${name}.ofx.bundle/Contents/Info.plist @ONLY)
        elseif(UNIX)
            target_link_options(${name}Ofx PRIVATE -Wl,--version-script=${OFX_DIR}/Support/include/linuxSymbols)
        endif()
    endfunction()

    lyricvst_ofx_plugin(lyricVST LyricVSTHostCore)
    if(LYRICVST_BUILD_AUDIOLAB)
        lyricvst_ofx_plugin(audioLAB AudioLabHostCore)
    endif()
else()
    message(WARNING "OpenFX Support library not found in ${OFX_DIR}; the DaVinci Resolve plug-ins are not built.")
endif()
