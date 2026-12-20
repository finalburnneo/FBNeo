fbneo_burner_sources = [
    'conc.cpp',
    'cong.cpp',
    'dat.cpp',
    'gamc.cpp',
    'gami.cpp',
    'image.cpp',
    'inputbuf.cpp',
    'ioapi.c',
    'misc.cpp',
    'sshot.cpp',
    'state.cpp',
    'statec.cpp',
    'unzip.c',
    'zipfn.cpp',
    '../dep/libs/libspng/spng.c',
    '../dep/libs/zip/zip.c',
    '../dep/libs/lzma/libchdr_lzma.c',
    '../dep/libs/zstd/zstddeclib.c',
    '../intf/audio/aud_dsp.cpp',
    '../intf/audio/aud_interface.cpp',
    '../intf/audio/lowpass2.cpp',
    '../intf/cd/cd_interface.cpp',
    '../intf/cd/cd_chd.cpp',
    '../burn/burn_hdd.cpp',
    '../burn/snd/burn_ost.cpp',
    '../intf/input/inp_interface.cpp',
    '../intf/interface.cpp',
    '../intf/video/vid_interface.cpp',
    '../intf/video/vid_support.cpp',
]

# intf/* headers come from the global include set; only third-party dep
# include dirs need listing here.
burner_lib_inc = [
    '../dep/libs/dr_libs',
    '../dep/libs/libspng',
    '../dep/libs/lzma',
    '../dep/libs/lzma/include',
    '../dep/libs/zip',
    '../dep/libs/zstd',
]

burner_lib_deps = [
    burn_dep,
    burn_devices_dep,
    burn_snd_dep,
    burn_drv_dep,
    cpu_dep,
    zlib_dep,
    libchdr_dep,
]
if include_7z
    burner_lib_deps += lib7z_dep
endif

if frontend == 'win32'
    burner_lib_inc += '../dep/kaillera/client'
    if cpp.get_id() == 'msvc'
        burner_lib_inc += '../dep/vc/include'
    else
        burner_lib_inc += '../dep/mingw/include'
    endif
    burner_lib_deps += lua_dep
elif frontend == 'sdl2'
    burner_lib_deps += dependency('sdl2')
endif

burner_lib_defs = ['-DCHDR_SYSTEM_ZLIB']
if include_7z
    burner_lib_defs += ['-DINCLUDE_7Z_SUPPORT']
endif
if ggpo_support
    fbneo_burner_sources += [
        'ggpo_net.cpp',
        '../dep/ggpo/lib/ggpo/bitvector.cpp',
        '../dep/ggpo/lib/ggpo/game_input.cpp',
        '../dep/ggpo/lib/ggpo/ggpo_main.cpp',
        '../dep/ggpo/lib/ggpo/input_queue.cpp',
        '../dep/ggpo/lib/ggpo/log.cpp',
        '../dep/ggpo/lib/ggpo/poll.cpp',
        '../dep/ggpo/lib/ggpo/sync.cpp',
        '../dep/ggpo/lib/ggpo/timesync.cpp',
        '../dep/ggpo/lib/ggpo/backends/p2p.cpp',
        '../dep/ggpo/lib/ggpo/backends/spectator.cpp',
        '../dep/ggpo/lib/ggpo/backends/synctest.cpp',
        '../dep/ggpo/lib/ggpo/network/udp.cpp',
        '../dep/ggpo/lib/ggpo/network/udp_proto.cpp',
    ]
    if host_machine.system() == 'windows'
        fbneo_burner_sources += '../dep/ggpo/lib/ggpo/platform_windows.cpp'
    else
        fbneo_burner_sources += '../dep/ggpo/lib/ggpo/platform_linux.cpp'
    endif
    burner_lib_inc += [
        '../dep/ggpo/include',
        '../dep/ggpo/lib/ggpo',
    ]
    burner_lib_defs += ['-DINCLUDE_GGPO_SUPPORT']
endif

burner_lib = static_library(
    'burner',
    fbneo_burner_sources,
    include_directories: [include_directories(burner_lib_inc), global_inc],
    dependencies: burner_lib_deps,
    c_args: burner_lib_defs + cc.get_supported_arguments(['-Wno-incompatible-pointer-types', '-Wno-implicit-function-declaration', '-Wno-int-conversion']),
    cpp_args: burner_lib_defs,
)

burner_dep = declare_dependency(
    link_with: burner_lib,
    include_directories: include_directories('.'),
    dependencies: burner_lib_deps,
)
