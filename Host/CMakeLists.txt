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

# --- After Effects -------------------------------------------------------------------------------
# Needs Adobe's After Effects SDK (a free download from Adobe, not redistributable):
#   -DAE_SDK_DIR=/path/to/AfterEffectsSDK/Examples     (the folder holding Headers/, Util/, Resources/)
# Windows: an .aex in build/AE/ ; macOS: a .plugin bundle. Copy it to After Effects'
# Plug-ins folder (see Host/README.md).
if(AE_SDK_DIR AND EXISTS ${AE_SDK_DIR}/Headers/AE_Effect.h)
    set(AE_COMMON_SOURCES
        AfterEffects/LyricVstAE.cpp
        AfterEffects/AeAudioBake.cpp
        ${AE_SDK_DIR}/Util/AEGP_SuiteHandler.cpp
        ${AE_SDK_DIR}/Util/MissingSuiteError.cpp)

    function(lyricvst_ae_plugin name core display_name match_name)
        if(WIN32)
            # The PiPL: preprocessed, turned into a resource by Adobe's PiPLTool.
            set(pipl_rr ${CMAKE_CURRENT_BINARY_DIR}/${name}_PiPL.rr)
            set(pipl_rrc ${CMAKE_CURRENT_BINARY_DIR}/${name}_PiPL.rrc)
            set(pipl_rc ${CMAKE_CURRENT_BINARY_DIR}/${name}_PiPL.rc)
            add_custom_command(OUTPUT ${pipl_rc}
                COMMAND cl /nologo /I "${AE_SDK_DIR}/Headers" /EP /DMSWindows /D_WIN64 /DAE_PROC_INTELx64
                        "/DLVAE_NAME=\"${display_name}\"" "/DLVAE_MATCH_NAME=\"${match_name}\""
                        ${CMAKE_CURRENT_SOURCE_DIR}/AfterEffects/LyricVstAE_PiPL.r > ${pipl_rr}
                COMMAND "${AE_SDK_DIR}/Resources/PiPLtool" ${pipl_rr} ${pipl_rrc}
                COMMAND cl /nologo /D "MSWindows" /EP ${pipl_rrc} > ${pipl_rc}
                DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/AfterEffects/LyricVstAE_PiPL.r
                VERBATIM)
            add_library(${name}AE MODULE ${AE_COMMON_SOURCES} ${pipl_rc})
            set_target_properties(${name}AE PROPERTIES PREFIX "" SUFFIX ".aex" OUTPUT_NAME ${name}
                LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/AE RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/AE)
        elseif(APPLE)
            add_library(${name}AE MODULE ${AE_COMMON_SOURCES})
            set_target_properties(${name}AE PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION plugin OUTPUT_NAME ${name}
                LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/AE
                MACOSX_BUNDLE_GUI_IDENTIFIER com.hainstorm.${name}.ae)
            # The PiPL, compiled with Xcode's Rez into the bundle's resources.
            set(pipl_rsrc ${CMAKE_CURRENT_BINARY_DIR}/${name}_PiPL.rsrc)
            add_custom_command(TARGET ${name}AE POST_BUILD
                COMMAND Rez -d __MACH__ -d LVAE_NAME=\\"${display_name}\\" -d LVAE_MATCH_NAME=\\"${match_name}\\"
                        -I "${AE_SDK_DIR}/Headers" -I "${AE_SDK_DIR}/Headers/SP" -I "${AE_SDK_DIR}/Resources"
                        -useDF ${CMAKE_CURRENT_SOURCE_DIR}/AfterEffects/LyricVstAE_PiPL.r -o ${pipl_rsrc}
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${name}AE>/Resources"
                COMMAND ${CMAKE_COMMAND} -E copy ${pipl_rsrc} "$<TARGET_BUNDLE_CONTENT_DIR:${name}AE>/Resources/${name}.rsrc"
                VERBATIM)
        else()
            message(WARNING "After Effects plug-ins are built on Windows and macOS only.")
            return()
        endif()
        target_include_directories(${name}AE PRIVATE ${AE_SDK_DIR}/Headers ${AE_SDK_DIR}/Headers/SP
            ${AE_SDK_DIR}/Util ${AE_SDK_DIR}/Resources)
        target_compile_definitions(${name}AE PRIVATE "LVAE_NAME=\"${display_name}\"" "LVAE_MATCH_NAME=\"${match_name}\"")
        target_link_libraries(${name}AE PRIVATE ${core} ${FFMPEG_LIBS})
        target_compile_features(${name}AE PRIVATE cxx_std_20)
    endfunction()

    lyricvst_ae_plugin(lyricVST LyricVSTHostCore "lyricVST" "HAINSTORM lyricVST")
    if(LYRICVST_BUILD_AUDIOLAB)
        lyricvst_ae_plugin(audioLAB AudioLabHostCore "audioLAB" "HAINSTORM audioLAB")
    endif()
elseif(AE_SDK_DIR)
    message(WARNING "AE_SDK_DIR=${AE_SDK_DIR} has no Headers/AE_Effect.h; the After Effects plug-ins are not built.")
endif()
