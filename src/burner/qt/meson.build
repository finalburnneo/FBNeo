qt6 = import('qt6')

qt6_dep = dependency('qt6', modules: ['Core', 'Gui', 'OpenGL', 'Widgets'])
sdl3_dep = dependency('sdl3', version: '>=3.2.0')

frontend_sources = files(
    'main.cpp',
    'config.cpp',
    'menu.cpp',
    'about.cpp',
    'avi.cpp',
    'bzip.cpp',
    'drv.cpp',
    'debugconsole.cpp',
    'debugger.cpp',
    'drvicons.cpp',
    'gameinfo.cpp',
    'hotkeys.cpp',
    'inpcheat.cpp',
    'ips_manager.cpp',
    'inpd.cpp',
    'macrorec.cpp',
    'inpdipsw.cpp',
    'luaconsole.cpp',
    'quickload.cpp',
    'cdlistcache.cpp',
    'neocdsel.cpp',
    'localise_gamelist.cpp',
    'media.cpp',
    'paletteviewer.cpp',
    'progress.cpp',
    'memcard.cpp',
    'popup.cpp',
    'replay.cpp',
    'romdata.cpp',
    'romdata_mgr.cpp',
    'roms.cpp',
    'run.cpp',
    'scrn.cpp',
    'sfactd.cpp',
    'shaderparams.cpp',
    'sel.cpp',
    'stated.cpp',
    'support_paths.cpp',
    'systeminfo.cpp',
    'stubs.cpp',
    'wave.cpp',
    '../cdlist.cpp',
    '../luaengine.cpp',
    '../luagd.cpp',
    '../luasav.cpp',
    '../../intf/audio/qt/aud_sdl3.cpp',
    '../../intf/input/qt/inp_qt.cpp',
    '../../intf/video/qt/gloverride.cpp',
    '../../intf/video/qt/vid_qt.cpp',
    '../../intf/video/scalers/2xpm.cpp',
    '../../intf/video/scalers/2xsai.cpp',
    '../../intf/video/scalers/crt.cpp',
    '../../intf/video/scalers/ddt3x.cpp',
    '../../intf/video/scalers/epx.cpp',
    '../../intf/video/scalers/hq2xs.cpp',
    '../../intf/video/scalers/hq2xs_16.cpp',
    '../../intf/video/scalers/hq3xs.cpp',
    '../../intf/video/scalers/hq_shared32.cpp',
    '../../intf/video/scalers/xbr.cpp',
    '../../intf/video/scalers/xbr32.cpp',
    '../../intf/video/scalers/2xsai16.cpp',
    '../../intf/video/scalers/eagle.cpp',
    '../../intf/video/scalers/hq2x.cpp',
    '../../intf/video/scalers/hq3x.cpp',
    '../../intf/video/scalers/hq4x.cpp',
    '../../intf/video/scalers/hqx.cpp',
    '../../intf/video/scalers/superscale.cpp',
    '../../intf/video/vid_softfx.cpp',
    '../../intf/cd/cd_img.cpp',
    '../../burn/burn_artwork.cpp',
    '../../dep/libs/plutosvg/plutosvg_all.c',
)

frontend_sources += custom_target(
    'qt_embedded_files',
    input: files('embed_files.py', '../../license.txt', '../resource/about.bmp', '../resource/splash.bmp', '../resource/default-splash-dark-mode.bmp', '../resource/fba.ico', '../resource/LV Cue Image.ico', '../resource/LV Chd Image.ico'),
    output: 'qt_embedded_files.h',
    command: [find_program('python3'), '@INPUT0@', '@OUTPUT@', 'license_txt=@INPUT1@', 'about_bmp=@INPUT2@', 'splash_bmp=@INPUT3@', 'splash_dark_bmp=@INPUT4@', 'app_ico=@INPUT5@', 'cd_cue_ico=@INPUT6@', 'cd_chd_ico=@INPUT7@'],
)

frontend_dep = declare_dependency(
    include_directories: include_directories(
        '.',
        '../../intf/audio/qt',
        '../../intf/input/qt',
        '../../intf/video/qt',
        '../../dep/libs/plutosvg',
        '../../dep/libs/libspng',
        '../../dep/libs/librashader',
    ),
    dependencies: [qt6_dep, sdl3_dep, lua_dep],
    compile_args: meson.get_compiler('cpp').get_id() == 'clang' ? meson.get_compiler('cpp').get_supported_arguments(['-Wno-register']) : [],
)

frontend_link_args = []

frontend_rpath = '$ORIGIN'


frontend_override_options = ['cpp_std=c++17']
