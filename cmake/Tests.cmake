function(ov_test name source library)
    add_executable(${name}_test tests/${source}.cpp)
    target_link_libraries(${name}_test PRIVATE ${library})
    add_test(NAME ${name} COMMAND ${name}_test ${ARGN})
endfunction()

ov_test(renderer Renderer ov_desktop)
ov_test(desktop SDLDesktop ov_desktop)

if(NOT TARGET ov_engine)
    return()
endif()

foreach(test IN ITEMS
    RuntimePosix TextEncoding FileCompressor CommandLine GameMedia GameStartup RemasterLog
    SoftwareBitmap SoftwareTerrain BitmapExport BinkPlayback UnicodeFont
    SDLApplication SDLKeyboard Mouse SoundEffects OfflineGame)
    ov_test(${test} ${test} ov_engine)
endforeach()

set(empty_dir "${CMAKE_CURRENT_BINARY_DIR}/empty-installation")
file(MAKE_DIRECTORY "${empty_dir}")
ov_test(GameLifecycle GameLifecycle ov_engine)
ov_test(MusicLifecycle MusicLifecycle ov_engine)
set_tests_properties(GameLifecycle MusicLifecycle PROPERTIES TIMEOUT 20
    WORKING_DIRECTORY "${empty_dir}"
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

set(OV_CULTURES2_DIR "" CACHE PATH "Cultures 2 installation for the main menu and campaign smoke test")
set(OV_GAME_LANGUAGE 1 CACHE STRING "Language ID for the main menu test")
set(OV_GAME_ARCHIVE "" CACHE FILEPATH "Game library containing a localized title screen and sounds")
set(OV_GAME_VIDEO "" CACHE FILEPATH "Cultures 2 Bink movie")
set(OV_MUSIC_DIRECTORY "" CACHE PATH "DataX/DM directory containing SGT scores and DLS banks")

if(OV_CULTURES2_DIR)
    # Keep configuration and saves out of the installation during the test.
    set(menu_dir "${CMAKE_CURRENT_BINARY_DIR}/menu-test")
    file(MAKE_DIRECTORY "${menu_dir}")
    file(CREATE_LINK "${OV_CULTURES2_DIR}/DataX" "${menu_dir}/DataX" SYMBOLIC)
    ov_test(native_menu NativeMenu ov_engine "${OV_GAME_LANGUAGE}")
    set_tests_properties(native_menu PROPERTIES TIMEOUT 90
        WORKING_DIRECTORY "${menu_dir}"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endif()

if(OV_GAME_ARCHIVE)
    add_test(NAME archive_sound COMMAND SoundEffects_test "${OV_GAME_ARCHIVE}")
    add_test(NAME archive_title COMMAND ov_viewer --archive "${OV_GAME_ARCHIVE}" --frames 2)
    set_tests_properties(archive_title PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()

if(OV_GAME_VIDEO)
    ov_test(video Video ov_engine "${OV_GAME_VIDEO}")
    set_tests_properties(video PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endif()

if(OV_ENABLE_DMUSIC AND OV_MUSIC_DIRECTORY)
    ov_test(music Music ov_engine "${OV_MUSIC_DIRECTORY}")
    set_tests_properties(music PROPERTIES TIMEOUT 20)
endif()
