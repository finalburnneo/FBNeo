# Atari drivers - self-describing driver group fragment.
# group_srcs: shared support compiled whenever any driver here is selected.
# drivers: per-driver component lists (seeded from the old group set;
#          refine individually, then verify with test_per_driver.py).
# Add a driver: drop d_<name>.cpp here and add a 'd_<name>.cpp': [...] entry.

group_desc = 'Atari drivers'
group_srcs = []
drivers = {
    'd_akkaarrh.cpp': ['earom', 'm6502', 'pokey', 'watchdog'],
    'd_arcadecl.cpp': ['atariic', 'atarimo', 'm68000', 'msm6295', 'slapstic', 't11', 'watchdog'],
    'd_atarig1.cpp': ['atariic', 'atarijsa', 'atarirle', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_atarig42.cpp': ['asic65', 'atariic', 'atarijsa', 'atarirle', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 'tms32010', 'tms5220', 'watchdog', 'ym2151'],
    'd_atarigt.cpp': ['atarirle', 'cage', 'm68000', 'tms32031'],
    'd_atarigx2.cpp': ['atarijsa', 'atarirle', 'm6502', 'm68000', 'msm6295', 'pokey', 'tms5220', 'ym2151'],
    'd_atarisy1.cpp': ['atariic', 'atarijsa', 'atarimo', 'dtimer', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_badlands.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_batman.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_blstroid.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_dragrace.cpp': ['m6800', 'watchdog'],
    'd_eprom.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_gauntlet.cpp': ['atariic', 'atarimo', 'm6502', 'm68000', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_klax.cpp': ['atariic', 'atarimo', 'm68000', 'msm6295', 'slapstic', 't11', 'watchdog'],
    'd_liberatr.cpp': ['earom', 'm6502', 'pokey', 'watchdog'],
    'd_marblmd2.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'ym2151'],
    'd_missile.cpp': ['m6502', 'pokey', 'watchdog'],
    'd_offtwall.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_rampart.cpp': ['atariic', 'atarimo', 'm68000', 'msm6295', 'slapstic', 't11', 'watchdog', 'ym2413'],
    'd_relief.cpp': ['atariic', 'atarimo', 'atarivad', 'm68000', 'msm6295', 'slapstic', 't11', 'watchdog', 'ym2413'],
    'd_shuuz.cpp': ['atariic', 'atarimo', 'atarivad', 'm68000', 'msm6295', 'slapstic', 't11', 'watchdog'],
    'd_skullxbo.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_skyraid.cpp': ['m6502', 'watchdog'],
    'd_thunderj.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_toobin.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_videopin.cpp': ['m6502', 'watchdog'],
    'd_vindictr.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_xybots.cpp': ['atariic', 'atarijsa', 'atarimo', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_atari2600.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_atarisy2.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
    'd_tunhunt.cpp': ['atariic', 'atarijsa', 'atarimo', 'atarivad', 'm6502', 'm68000', 'msm6295', 'pokey', 'slapstic', 't11', 'tms5220', 'watchdog', 'ym2151'],
}
