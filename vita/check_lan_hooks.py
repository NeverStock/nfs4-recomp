"""Check native LAN calls in a translated direct-rendering build."""
import argparse
from pathlib import Path
import re


def check_lan_hooks(folder):
    # Check the owning function too. Several distinct AI and physics
    # passes call the same guard, and missing one can restart local AI.
    expected = {
        'front_MainLoop__14tFEApplicationP5tMenu': ('menu(', '0x110u)', '0x111u)'),
        'front_ProcessInput__9tMenuNFS47tPlayerR13tInputKeyTypeR12tMenuCommand': ('menu(',),
        'front_Draw__9tMenuNFS4': ('menu(', 'c.SP,row)'),
        'front_Front_BuildStream__FPi': ('menu(', '0x112u)'),
        'nfs4_Hud_RenderStatsView__Fv': ('menu(', '0x113u)', '0x114u)'),
        'nfs4_Nfs2_GameModuleStartUp__FPi': ('Hook::Setup,',),
        'nfs4_Cars_InitializeCarTablesFlagsAndCounters__FP8Car_tObj': ('Hook::Car,', 'Hook::AfterCar,'),
        'nfs4_Cars_CleanUp__Fv': ('Hook::Cleanup,',),
        'nfs4_SimQueue_SetCurrentInput__Fi': ('Hook::Tick,',),
        'nfs4_Sim_ProcessSimSchedules__Fv': ('Hook::TrafficHalf,m,m.ReadU32(0x8011f368u)',),
        'nfs4_Physics_RampCarControlValues__FP8Car_tObj': ('Hook::Controls,',),
        'nfs4_Input_Store__Fv': ('admitInput()',),
        'nfs4_Replay_DoReplay__FP8Car_tObj': ('input(m,c.A0)',),
        'nfs4_Control_Human__FP8Car_tObj': ('input(m,c.A0)',),
        'nfs4_Collide_CheckForCollisionBetween__FP13BO_tNewtonObjT0': ('pair(m,c.A0,c.A1,false)',),
        'nfs4_Collide_DoObjectObjectCollision__FP13BO_tNewtonObjT0P8coorddefT2': ('pair(m,c.A0,c.A1,true)',),
        'nfs4_func_8007ACE4': ('Hook::Music,',),
        'nfs4_Input_Interface__FUli': ('Hook::MusicInput,',),
        'nfs4_HighExecute__14AIHigh_Traffic': ('remoteTraffic(m.ReadU32(c.A0))',),
        'nfs4_AIPhysic_Main__FP8Car_tObj': ('remoteTraffic(c.A0)',),
        'nfs4_func_80076B90': ('presentTraffic(', 'prepareBlockade('),
        'nfs4_func_800644B4': ('remotePursuit()',),
        'nfs4_HandleCops__13AIHigh_Player': ('remotePursuit()',),
        'nfs4_Newton_CheckForSpikeBelts__FP13BO_tNewtonObj': ('remotePursuit()',),
        'nfs4_SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t': ('Hook::Blockade,',),
        'nfs4_func_800B92D8': ('Hook::PursuitEnd,',),
        'nfs4_Stats_TrackEndGame__Fv': ('pursuitEnded()',),
    }
    calls = {}
    function = re.compile(r'^void ((?:front|nfs4)_\w+)\(Cpu& c, Memory& m\) \{', re.M)
    for module in ('front', 'nfs4'):
        for path in Path(folder).glob(module+'_*.cpp'):
            source = path.read_text(encoding='utf-8')
            if 'nfs4lan::' not in source:
                continue
            parts = function.split(source)
            for name, body in zip(parts[1::2], parts[2::2]):
                if name in expected:
                    calls[name] = ''.join(''.join(line.split()) for line in body.splitlines()
                                          if 'nfs4lan::' in line and not line.lstrip().startswith('//'))
    missing = [f'{name} ({call})' for name, hooks in expected.items()
               for call in hooks if call not in calls.get(name, '')]
    if missing:
        raise ValueError('Missing translated LAN hooks in '+', '.join(missing))
    print(f'Checked LAN calls in {len(expected)} translated functions', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    check_lan_hooks(parser.parse_args().folder)
