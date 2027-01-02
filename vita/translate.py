"""Lower RecompOne's generated game functions and patch calls to freestanding C++."""
import argparse
from collections import defaultdict
from pathlib import Path
import re
from scalar_flow import simplify, group_arithmetic, fuse_order_packets, pack_stack_runs, fuse_tagged_access, group_register_spans

def presentation_hooks(name,body):
    # Sample once per frame, before projection. Keep the camera calculation
    # on simulation poses and scope vehicle overrides to one world view.
    hooks={
        'Render_StartFrameRender__Fv': ('nfs4_Draw_StartFrameRender__Fv(c, m);',
            'void motion_frame(Memory&); motion_frame(m);'),
        'Camera_GetViewInfo__FiP17DRender_tCalcViewi': ('L80085C74: ;',
            'void motion_camera(Memory&,u32,u32); motion_camera(m,c.S1,c.S3);'),
        'Render_StartRenderingWorldView__Fi': ('nfs4_Camera_SetCamera__FP13DRender_tView(c, m);',
            'void motion_vehicles(Memory&); motion_vehicles(m);'),
        'func_800B0868': ('nfs4_Newton_CalcRealShadowCoordinates__FP8Car_tObji(c, m);',
            'void motion_shadow(Memory&,u32); motion_shadow(m,c.S5);'),
        'Render_RenderPlayerView__Fii': ('nfs4_func_800B3F80(c, m);',
            'void motion_restore(); motion_restore();'),
        'Sim_ProcessPause__Fv': ('nfs4_MPause_Logic__Fv(c, m);',
            'void motion_reset(); motion_reset();'),
        'Nfs2_ResetGame__Fv': ('nfs4_Sim_Restart__Fv(c, m);',
            'void motion_reset(); motion_reset();'),
    }
    if name not in hooks:return body
    edge,call=hooks[name]
    if body.count(edge)!=1:raise ValueError('Presentation boundary changed: '+name)
    return body.replace(edge,edge+'\n#if defined(__vita__) || defined(__SWITCH__)\n'
                        '        { '+call+' }\n#endif')

def music_queue(name,body):
    """Reserve the second request both when sizing and when opening a stream."""
    def before(edge,add):
        nonlocal body
        if body.count(edge)!=1:raise ValueError('Unexpected music dispatch at '+edge)
        body=body.replace(edge,add+edge)
    if name in ('AudioMus_DriverStartUp__Fii','AudioMus_SysStartUp__FiiPc'):
        before('        nfs4_SNDSTRM_overhead(c, m);','        c.A0=2u; PgxpCpu_Invalidate(4);\n')
        if name=='AudioMus_DriverStartUp__Fii':
            before('        nfs4_SNDSTRM_create(c, m);','        c.A1=2u; PgxpCpu_Invalidate(5);\n')
    if name!='func_8007AE4C':return body
    body="""        bool ahead=false;
        // Only the fields changed by song selection and the queue call.
        // Roll them back if the driver cannot accept the second request.
        constexpr u32 fields[]={0xc,0x14,0x28,0x74,0x110,0x114,0x118,0x11c,0x120,0x128,0x12c};
        u32 prior[sizeof(fields)/sizeof(fields[0])];
"""+body
    edge='        L8007B0B0: ;\n'
    if body.count(edge)!=1:raise ValueError('Music advance changed')
    body=body.replace(edge,edge+'''        // Automatic advance only, when the tail of the old request is
        // entirely buffered. The original code chooses the track (including
        // shuffle) and owns the queue. A manual skip still purges both.
        if(Display_RaceActive && mem.ReadU32(c.A3+0x8c)==1 && mem.ReadU32(c.A3+0x98)==2 &&
           !mem.ReadU32(c.A3+0x1c) && mem.ReadU32(c.A3+8)){
            const u32 tail=mem.ReadU32(c.A3+0xa0);
            ahead=tail<=2200 && tail<=mem.ReadU32(c.A3+0xa4);
            if(ahead)for(unsigned i=0;i<sizeof(fields)/sizeof(fields[0]);++i)
                prior[i]=mem.ReadU32(c.A3+fields[i]);
        }
''')
    start=body.index(edge)
    cut=body.index('        if (c.V0 != 0u) {',start)
    if cut-start>800 or '0x8C' not in body[start:cut]:raise ValueError('Music status branch moved')
    body=body[:cut]+body[cut:].replace('if (c.V0 != 0u) {','if (!ahead && c.V0 != 0u) {',1)
    vol='        nfs4_SNDSTRM_vol(c, m);'
    if body.count(vol)!=1:raise ValueError('Music volume changed')
    body=body.replace(vol,'        if(!ahead)nfs4_SNDSTRM_vol(c, m);')
    # Until the decoder actually changes requests, the reported buffer
    # describes the previous song. Do not use it to release the new fade.
    guard='        L8007AFC0: ;\n'
    if body.count(guard)!=1:raise ValueError('Music pending state changed')
    body=body.replace(guard,guard+'''        if(mem.ReadU32(c.A3+0x8c)>1 && mem.ReadU32(c.A3+0x90)!=mem.ReadU32(c.A3+0x74))
            goto L8007B1F4;
''')
    before('        nfs4_AudioMus_SetCurrentSongInfo__Fv(c, m);',"""
        {
            extern bool full_race_test(void);
            void log_line(const char*,...);
            const u32 p=mem.ReadU32(c.GP+0x1d8);
            if(full_race_test())log_line("Music active %u buffered %u ms",
                mem.ReadU32(p+0x90),mem.ReadU32(p+0xa4));
        }
""")
    edge='        c.RA = 0x8007B1E4u;'
    if body.count(edge)!=1:raise ValueError('Music queue call changed')
    offset=body.index('        nfs4_func_8007ACE4(c, m);',body.index(edge))
    end=body.index('\n',offset)
    body=body[:end]+'''
        if(ahead){
            extern bool full_race_test(void);
            void log_line(const char*,...);
            const u32 p=mem.ReadU32(c.GP+0x1d8);
            if(int(mem.ReadU32(p+0x74))<0){
                for(unsigned i=0;i<sizeof(fields)/sizeof(fields[0]);++i)
                    mem.WriteU32(p+fields[i],prior[i]);
                if(full_race_test())log_line("Music queue declined");
                goto L8007B1F4;
            }
            if(full_race_test())log_line("Music queue current %u next %d tail %u ms",
                mem.ReadU32(p+0x90),int(mem.ReadU32(p+0x74)),mem.ReadU32(p+0xa0));
        }
'''+body[end:]
    return body

def simulation_regions(name, body, vehicle_jobs=False, independent=False, part_transforms=False):
    """Isolate scalar regions without replaying dispatch, I/O or interrupts."""
    helpers = []
    if independent and name=='Flare_CarShapedHalo__FiP7COORD16N21siP15Draw_FlareCache':
        angle='        nfs4_fixedatan(c, m);'
        if (body.count(angle)!=1 or '0x800CDBA0u' not in body or
                body.count('nfs4_RotMatrixZ(c, m);')!=3 or
                body.count('nfs4_VectorNormal(c, m);')!=1 or
                'c.T3 = mem.ReadWordLeft(c.T3, (c.T2 + 0x3u));' not in body):
            raise ValueError('Car halo angle call changed')
        helpers.append('void halo_angle(Cpu&,Memory&);\n')
        body=body.replace(angle,'        halo_angle(c, m);')
        helpers.append('namespace geometry {bool flare_basis(Cpu&,Memory&,u32,u32,unsigned,unsigned);}\n')
        op='        Gte_MvmvaOp(12, false, 0, 3, 3);'
        if body.count(op)!=9:raise ValueError('Halo rotation count changed')
        pos=0
        for src,dst,offset,target in [('V0','S0',120,152),('V1','V1',144,144),('S1','S1',80,80)]:
            start=body.index(f'        c.T4 = projected_cpu::read_tagged<u16>(mem, c.{src}, 12);',pos)
            last=body.index(op,body.index(op,body.index(op,start)+1)+1)
            end=body.index('\n',body.index('        mem.WriteU16((c.V0 + 0xCu), (u16)c.T6);',last))+1
            original=body[start:end]
            if (original.count('projected_cpu::read_tagged<u16>')!=9 or original.count('mem.WriteU16(')!=9
                    or original.count('Gte_Read(')!=9 or original.count('Gte_Write(')!=9
                    or 'Interrupts_Poll(' in original or 'goto ' in original or 'nfs4_' in original
                    or f'c.V0 = c.SP + 0x{target+4:X}u;' not in original):
                raise ValueError('Halo rotation sequence changed')
            block=(f'        if(!geometry::flare_basis(c,m,c.{src},c.{dst},{offset},{target})){{\n'
                   +original+'        }\n')
            body=body[:start]+block+body[end:]
            pos=start+len(block)
    if name=='RawFindClosestQuad__FP8coorddefP12BWorldSm_Pos':
        start=body.index('        L8007FC98: ;\n')+len('        L8007FC98: ;\n')
        end=body.index('        L80080250: ;',start)
        search=body[start:end]
        exits={s for s in re.findall(r'goto (L\w+);',search) if s+':' not in search}
        if (exits!={'L8007FC00','L80080250'} or search.count('Interrupts_Poll(')!=4 or
                search.count('nfs4_GetFirstStmQuadPts__FP12BWorldSm_PosP8CCOORD16(c, m);')!=4 or
                search.count('nfs4_BworldSm_UpdateSimQuad__FP12BWorldSm_Pos(c, m);')!=3 or
                search.count('nfs4_BworldSm_IsSimQuadValid__FP12BWorldSm_Pos(c, m);')!=4):
            raise ValueError('Road slice search changed')
        search=search.replace('goto L8007FC00;','return true;').replace('goto L80080250;','return false;')
        helpers.append('static bool search_road(Cpu& c,Memory& m,int direction){\n'
                       '    auto& mem=m;\n'
                       '    if(direction>0)goto L8007FD30;\n'
                       '    if(direction<0)goto L80080004;\n'+search+'    return false;\n}\n')
        body=body[:start]+(
            '#ifdef NFS4_VERIFY_SIMULATION\n'
            '        bool check_road_search(Cpu&,Memory&,bool(*)(Cpu&,Memory&,int));\n'
            '        if(check_road_search(c,m,search_road))goto L8007FC00;\n'
            '#else\n'
            '        int prepare_road_search(Cpu&,Memory&);\n'
            '        if(search_road(c,m,prepare_road_search(c,m)))goto L8007FC00;\n'
            '#endif\n')+body[end:]
    if name=='Camera_CheckWallCollisions__FiP8coorddef':
        # Each direction has a different collision exit and guest return
        # addresses. Leave the last iteration in the original loop.
        for head,exit_label,step in [('L80084B58','L80084C88',0),('L80084D08','L80084EBC',4),
                                     ('L80084ED8','L8008508C',-4)]:
            start=body.index(f'        {head}: ;\n')
            end=body.index(f'        {exit_label}: ;',start)
            loop=body[start:end]
            poll='        Interrupts_Poll(c, m);'
            calls=re.findall(r'nfs4_(\w+)\(c, m\);',loop)
            setup=['intsincos']+['fixedmult']*4 if step else []
            exits={exit_label:1} if step else {exit_label:1,'L80084C8C':3}
            if (loop.count(poll)!=1 or loop.count(f'goto {head};')!=1 or
                    any(loop.count(f'goto {label};')!=count for label,count in exits.items()) or
                    calls!=setup+['BWorldSm_FindClosestQuadMaxIterations__FP8coorddefP12BWorldSm_Posi',
                                  'Camera_TooSteep__FiP12BWorldSm_Pos']):
                raise ValueError('Camera wall search changed')
            audit=loop.replace(poll,'        if(!visits--)return true;\n'+poll)
            for label in exits:
                audit=audit.replace(f'goto {label};','return false;')
            helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                           f'static bool probe_{head}(Cpu& c,Memory& m,unsigned visits){{\n'
                           '    auto& mem=m;\n'+audit+'    return false;\n}\n#endif\n')
            body=body[:start]+loop.replace(poll,
                '#ifdef NFS4_VERIFY_SIMULATION\n'
                '        bool check_camera_probes(Cpu&,Memory&,int,bool(*)(Cpu&,Memory&,unsigned));\n'
                f'        if(check_camera_probes(c,m,{step},probe_{head}))goto {head};\n'
                '#else\n'
                '        unsigned skip_camera_probes(Cpu&,Memory&,int);\n'
                f'        skip_camera_probes(c,m,{step});\n'
                '#endif\n'+poll)+body[end:]
    def replace(start, end, kind, native, original):
        nonlocal body
        reference = native+'_reference'
        helpers.append(f'static void {reference}(Cpu& c,Memory& m){{\n'
                       f'    auto& mem=m;\n{original}}}\n')
        body = body[:start]+(
            f'        bool {native}(Cpu&,Memory&);\n'
            '#ifdef NFS4_VERIFY_SIMULATION\n'
            '        void check_simulation(Cpu&,Memory&,unsigned,bool(*)(Cpu&,Memory&),GameFunction);\n'
            f'        check_simulation(c,m,{kind},{native},{reference});\n'
            '#else\n'
            f'        if(!{native}(c,m)){reference}(c,m);\n'
            '#endif\n')+body[end:]
    if independent and name=='Sim_MainGameLoop__Fv':
        # The input IRQ owns the producer clock. One iteration may handle a
        # replay, an extra schedule or a camera-only tick. Keep those intact.
        start=body.index('        L800B7D90: ;')
        end=body.index('        L800B7E68: ;',start)
        tick=body[start:end]
        if (tick.count('goto L800B7D90;')!=1 or tick.count('goto L800B7E70;')!=1 or
                tick.count('nfs4_Sim_ProcessSimSchedules__Fv(')!=2 or
                tick.count('nfs4_SimQueue_SetCurrentInput__Fi(')!=1):
            raise ValueError('Simulation input loop changed')
        tick=tick.replace('goto L800B7D90;', 'return true;').replace('goto L800B7E70;', 'return false;')
        helpers.append('static bool input_tick(Cpu& c,Memory& m){auto& mem=m;\n'+tick+'}\n')
        body=body[:start]+('        void advance_simulation(Cpu&,Memory&,bool(*)(Cpu&,Memory&));\n'
                           '        advance_simulation(c,m,input_tick);\n'
                           '        goto L800B7E70;\n')+body[end:]
    if independent and name=='Newton_QDUpdateVel__FP13BO_tNewtonObj':
        start=body.index('        c.V0 = mem.ReadU8((c.S2 + 0x91u));')
        end=body.index('        L800A2A40: ;',start)+len('        L800A2A40: ;\n')
        original=body[start:end]
        if original.count('nfs4_fixedmult(')!=2 or 'Interrupts_Poll' in original:
            raise ValueError('Vehicle integrator changed')
        replace(start,end,22,'advance_vehicle',original)
    if name=='ObjectClipped__FP13DRender_tViewiP8coorddefP25Draw_tGiveShelbyMoreCache':
        if (body.count('0x800C99B8u')!=1 or body.count('nfs4_transform(c, m);')!=1 or
                'Interrupts_Poll(' in body or 'L800C9A14: ;' not in body):
            raise ValueError('Track object clipping changed')
        start=body.index('        { auto _v = c.SP; c.SP = c.SP - 0x48u;')
        replace(start,len(body),19,'object_clipped',body[start:])
    if name=='func_800C47B4':
        start=body.index('        c.V0 = projected_cpu::read_tagged<u32>(mem, c.S0, 2);')
        end=body.index('        c.RA = 0x800C48CCu;',start)
        original=body[start:end]
        if (original.count('mem.WriteU16(')!=12 or original.count('write_tagged(')!=3 or
                '0x1184u' not in original or 'Interrupts_Poll(' in original):
            raise ValueError('Vehicle lamp transform changed')
        replace(start,end,23,'car_light_transform',original)
    if name.startswith('DrawC_PrimStart__'):
        start=body.index('        L800BFCD4: ;')
        end=body.index('        c.V0 = 0x80140000u;',start)
        original=body[start:end]
        if (original.count('Interrupts_Poll(')!=1 or original.count('goto L800BFCD4;')!=1 or
                original.count('mem.WriteU16(c.V0, (u16)0u);')!=1):
            raise ValueError('Vehicle slot reset changed')
        replace(start,end,24,'clear_car_slots',original)
    setup={
        'DrawW_WorldSetUpMatrix__FP10matrixtdefP6MATRIX':(20,'world_matrix','mem.WriteU16(',9),
        'DrawW_WorldSetUpTranslation__FP8coorddefP6MATRIX':(21,'world_translation','write_tagged(',3),
    }
    if name in setup:
        kind,native,store,count=setup[name]
        start=body.index('        c.V0 = projected_cpu::read_tagged<u32>(mem, c.A0, 2);')
        end=body.index('        c.T4 = projected_cpu::read_tagged',start)
        original=body[start:end]
        if original.count(store)!=count or 'Interrupts_Poll(' in original:
            raise ValueError('Track object matrix setup changed')
        replace(start,end,kind,native,original)
    if name=='Newton_FindGroundElevationAndNormal__FP13BO_tNewtonObjP8coorddef':
        start=body.index('        c.V0 = projected_cpu::read_tagged<u32>(mem, (c.S4 + 0xFCu), 2);')
        end=body.index('        L800A0CD8: ;',start)
        original=body[start:end]
        if original.count('Interrupts_Poll(')!=1 or original.count('PgxpCpu_Mult(')!=9 or 'goto L800A0C94;' not in original:
            raise ValueError('Vehicle contact preparation changed')
        replace(start,end,13,'vehicle_contacts',original)
    if name=='func_800ACDF8':
        start=body.index('\n',body.index('L800ACEE0:'))+1
        end=body.index('        c.A1 = projected_cpu::read_tagged<u32>(mem, (c.S5 + 0x420u), 5);',start)
        original=body[start:end]
        if original.count('nfs4_fixedmult(c, m);')!=18 or original.count('write_tagged(')!=5 or '0x800AD028u' not in original:
            raise ValueError('Vehicle basis transforms changed')
        replace(start,end,10,'vehicle_basis',original)
    if name=='func_800B0868':
        for label,limit,kind,native in [('L800B1044','L800B1314',14,'vehicle_body_parts'),
                                         ('L800B1330','L800B13C4',15,'vehicle_lamp_parts')]:
            start=body.index('        '+label+': ;')
            end=body.index('        '+limit+': ;',start)
            original=body[start:end]
            if original.count('Interrupts_Poll(')!=1 or original.count('goto '+label+';')!=1 or original.count('mem.WriteU8(')!=1:
                raise ValueError('Vehicle part selection changed')
            # Only accepted paths enter the oracle. Unknown table targets
            # retain the original switch and control flow in the game.
            labels=set(re.findall(r'(L[0-9A-F]+): ;',original))
            def target(match):
                dest=match[1]
                if dest=='L800B13C4':return 'return;'
                if dest in labels:return match[0]
                return 'unavailable("Unexpected vehicle branch",0x'+dest[1:]+'u);'
            oracle=re.sub(r'goto (L[0-9A-F]+);',target,original)
            oracle=oracle.replace('Dispatcher_Call(c, m, c.V0); return;', 'unavailable("Unexpected part type",c.V0);')
            helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                           f'static void {native}_original(Cpu& c,Memory& m){{\n'
                           '    auto& mem=m;\n'+oracle+'}\n#endif\n')
            direct=(f'        bool {native}(Cpu&,Memory&);\n'
                    '#ifdef NFS4_VERIFY_SIMULATION\n'
                    '        bool try_simulation(Cpu&,Memory&,unsigned,bool(*)(Cpu&,Memory&),GameFunction);\n'
                    f'        if(try_simulation(c,m,{kind},{native},{native}_original))goto L800B13C4;\n'
                    '#else\n'
                    f'        if({native}(c,m))goto L800B13C4;\n'
                    '#endif\n')
            body=body[:start]+direct+body[start:]
        start=body.index('        L800B142C: ;')
        end=body.index('        if (c.V0 != 0u) {',body.index('goto L800B189C;',body.index('goto L800B189C;',start)+1))
        last=body.index('        L800B189C: ;',end)
        tail=body[last:body.index('        L800B18A8: ;',last)]
        loop=body[start:end]
        if loop.count('goto L800B189C;')!=2 or loop.count('Interrupts_Poll(')!=1 or tail.count('goto L800B142C;')!=1:
            raise ValueError('Vehicle pose loop changed')
        audit=loop.replace('goto L800B18A8;', 'return 2;').replace(
            '        Interrupts_Poll(c, m);','        if(!visits)return 0;\n        --visits;Interrupts_Poll(c,m);')
        helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                       'static unsigned pose_reference(Cpu& c,Memory& m,unsigned visits){\n'
                       '    auto& mem=m;\n'+audit+'        return 1;\n'+tail+'}\n#endif\n')
        body=body[:start]+loop.replace('        Interrupts_Poll(c, m);',
            '        {\n'
            '#ifdef NFS4_VERIFY_SIMULATION\n'
            '          unsigned check_pose(Cpu&,Memory&,unsigned(*)(Cpu&,Memory&,unsigned));\n'
            '          const auto action=check_pose(c,m,pose_reference);\n'
            '#else\n'
            '          unsigned select_pose_part(Cpu&,Memory&);\n'
            '          const auto action=select_pose_part(c,m);\n'
            '#endif\n'
            '          if(action==2)goto L800B18A8;\n'
            '          if(action==1)goto pose_active;\n'
            '        }\n        Interrupts_Poll(c, m);')+'        pose_active: ;\n'+body[end:]
        if independent or part_transforms:
            start=body.index('\n',body.index('        pose_active: ;'))+1
            last='        nfs4_transform(c, m);\n'
            end=body.index(last,body.index(last,start)+len(last))+len(last)
            original=body[start:end]
            if ('0x800B15CCu' not in original or '0x800B1638u' not in original or
                    original.count('write_tagged(')!=6 or 'Interrupts_Poll(' in original):
                raise ValueError('Vehicle part transforms changed')
            replace(start,end,30,'vehicle_part_position',original)
    if name=='resident_material':
        start=body.index('\n',body.index('NativeVisiblePart: ;'))+1
        first=body.index('        if(!use_resident_car_part(c,m,parts))',start)
        second=body.index('        if(!use_resident_car_part(c,m,parts))',first+1)
        light=body.index('        { auto _v = c.S1; c.V0 = (int)c.S1 < 28',body.index('goto L800B322C;',start))
        opaque=body.index('        L800B322C: ;',light)
        far=body.index('        L800B3304: ;',first)
        if (body[light:opaque].count('TrackGeometry_DrawCarPart')!=1 or
                body[first:second].count('direct::RenderRacePart')!=1 or
                '0x800B32FCu' not in body[start:first] or '0x800B3324u' not in body[far:second]):
            raise ValueError('Resident car material path changed')
        # Accepted paths have a visibility byte below 17. Skip the billboard
        # renderer in the oracle and stop before either real draw call.
        oracle=body[start:light]+'        unavailable("Unexpected car glow",c.T1);\n'
        oracle+=body[opaque:first]+'        return;\n'+body[far:second]
        helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                       'static void vehicle_material_reference(Cpu& c,Memory& m){\n'
                       '    auto& mem=m;\n'+oracle+'}\n#endif\n')
        body=body[:start]+(
            '        bool vehicle_material(Cpu&,Memory&);\n'
            '#ifdef NFS4_VERIFY_SIMULATION\n'
            '        bool try_simulation(Cpu&,Memory&,unsigned,bool(*)(Cpu&,Memory&),GameFunction);\n'
            '        if(try_simulation(c,m,16,vehicle_material,vehicle_material_reference))goto NativeBodyDraw;\n'
            '#else\n'
            '        if(vehicle_material(c,m))goto NativeBodyDraw;\n'
            '#endif\n')+body[start:second]+'        NativeBodyDraw: ;\n'+body[second:]
    if name=='systemtask':
        top='        L800E7838: ;\n'
        first=body.index(top)
        last=body.index('        L800E78BC: ;',first)
        loop=body[first:last]
        call='        Dispatcher_Call(c, m, c.A2);'
        if loop.count(call)!=1 or loop.count('Interrupts_Poll(')!=1 or loop.count('goto L800E7838;')!=1:
            raise ValueError('System task schedule changed')
        original=loop.replace(call,'        unavailable("Unexpected scheduled task",c.A2);')
        original=original.replace('goto L800E7838;','if(--visits)goto L800E7838;\n            return;')
        helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                       'static void sleeping_reference(Cpu& c,Memory& m,unsigned visits){\n'
                       '    auto& mem=m;\n'+original+'}\n#endif\n')
        body=body.replace(top,top+'''        {
#ifdef NFS4_VERIFY_SIMULATION
            unsigned check_sleeping_tasks(Cpu&,Memory&,void(*)(Cpu&,Memory&,unsigned));
            const auto skipped=check_sleeping_tasks(c,m,sleeping_reference);
#else
            unsigned sleeping_tasks(Cpu&,Memory&);
            const auto skipped=sleeping_tasks(c,m);
#endif
            if(skipped&&c.S1==16)goto L800E78BC;
        }
''')
    if vehicle_jobs and name=='AIHigh_Execute__Fv':
        start=body.index('        L8005BA2C: ;')
        end=body.index('        L8005BAEC: ;',start)
        iteration=body[start:end].replace('goto L8005BAEC;','return;').replace('goto L8005BA2C;','return;')
        if iteration.count('Interrupts_Poll(')!=1:raise ValueError('AI scheduling changed')
        helpers.append('static void decision_reference(Cpu& c,Memory& m){auto& mem=m;\n'+iteration+'}\n')
        body=body[:start]+body[start:].replace('        L8005BA2C: ;\n',
            '        L8005BA2C: ;\n'
            '        bool step_decisions(Cpu&,Memory&,GameFunction);\n'
            '        if(step_decisions(c,m,decision_reference))goto L8005BA2C;\n',1)
    if name=='Sched_Execute__FP15Sched_tSchedule':
        start=body.index('        c.V0 = projected_cpu::read_tagged',body.index('L800B7200:'))
        end=body.index('        Dispatcher_Call(c, m, c.V0);',start)
        original=body[start:end]
        if original.count('goto L800B721C;')!=1 or original.count('read_tagged')!=2:
            raise ValueError('Schedule dispatch changed')
        replace(start,end,11,'schedule_slot',original.replace('goto L800B721C;','return;'))
        body=body.replace('        Dispatcher_Call(c, m, c.V0);\n        L800B721C: ;',
                          '        if(c.V0)Dispatcher_Call(c,m,c.V0);')
        start=body.index('        c.V0 = projected_cpu::read_tagged',body.index('if(c.V0)Dispatcher_Call'))
        end=body.index('        L800B7230:',start)
        original=body[start:end]
        if original.count('goto L800B7200;')!=1 or original.count('c.S0 = c.S0 + 0x10u;')!=2:
            raise ValueError('Schedule advance changed')
        replace(start,end,12,'schedule_advance',original.replace('goto L800B7200;','return;'))
        body=body.replace('        L800B7230:', '        if(c.V0)goto L800B7200;\n        L800B7230:')
        helpers.append('#ifdef NFS4_VERIFY_SIMULATION\n'
                       'static void schedule_next_reference(Cpu& c,Memory& m){\n'
                       '    schedule_advance_reference(c,m);\n'
                       '    if(!c.V0)unavailable("Unexpected schedule end",c.S1);\n'
                       '    Interrupts_Poll(c,m);\n'
                       '    schedule_slot_reference(c,m);\n}\n#endif\n')
        dispatch='        if(c.V0)Dispatcher_Call(c,m,c.V0);'
        if body.count(dispatch)!=1:raise ValueError('Schedule callback changed')
        callback=dispatch
        if vehicle_jobs:
            callback=('        bool step_vehicles(Cpu&,Memory&);\n'
                      '        if(c.V0&&!step_vehicles(c,m))Dispatcher_Call(c,m,c.V0);')
        body=body.replace(dispatch,
            '        NativeCallback: ;\n'+callback+'\n'
            '        bool schedule_next(Cpu&,Memory&);\n'
            '#ifdef NFS4_VERIFY_SIMULATION\n'
            '        bool try_simulation(Cpu&,Memory&,unsigned,bool(*)(Cpu&,Memory&),GameFunction);\n'
            '        if(try_simulation(c,m,17,schedule_next,schedule_next_reference))goto NativeCallback;\n'
            '#else\n'
            '        if(schedule_next(c,m))goto NativeCallback;\n'
            '#endif')
    if name=='Draw_kCtrlSkidmark__FP18Draw_tCtrlSkidmark':
        start=body.index('        { auto _lw = mem.ReadU32(c.V1); Gte_Write(0,',body.index('L800C9FE4:'))
        end=body.index('        L800CA198:',start)
        if body[start:end].count('TrackGeometry_ProjectCorner(corner, worldScale, 4.0f);')!=4:
            raise ValueError('Skidmark projection changed')
        body=body[:start]+(
            '        { int project_skid_quad(Cpu&,Memory&,int&,float,Vertex&,direct::TyreSegment&);\n'
            '          int visible=project_skid_quad(c,m,corner,worldScale,skidStart,tyre);\n'
            '          if(visible>0)goto L800CA198;\n'
            '          if(!visible)goto L800CA340; }\n')+body[start:]
        if body.count('Vertex skidStart{};')!=1 or body.count('direct::Skidmark(c, m, skidStart)')!=1:
            raise ValueError('Tyre draw site changed')
        body=body.replace('Vertex skidStart{};', 'Vertex skidStart{}; direct::TyreSegment tyre;')
        body=body.replace('direct::Skidmark(c, m, skidStart)', 'direct::Skidmark(c, m, skidStart,tyre)')
    return ''.join(helpers),body


ROOT = Path(__file__).resolve().parent.parent
RUNTIME = ROOT / 'external/RecompOne/RecompOne.Runtime'
MODULES = ('main', 'front', 'nfs4')
METHOD = re.compile(r'public static void (\w+)_Orig\(CpuContext c, IMemory m\)\s*'
                    r'(?:\{(.*?)\n    \}|=> ([^\n]+))', re.S)
ADDRESS = re.compile(r'\[(0x[0-9A-F]+)u\] = nfs4_(\w+)\.(\w+)')
QUALIFIED = re.compile(r'\b(?:RecompOne\.Runtime\.|Nfs4Port\.)?'
                       r'(?:Sdk\.|Pgxp\.|Hle\.|Patches\.)?'
                       r'([A-Z]\w*)\.(\w+)')
TYPES = {'var':'auto', 'uint':'u32', 'ushort':'u16', 'byte':'u8', 'sbyte':'int8_t',
         'short':'int16_t','long':'int64_t','ulong':'uint64_t','CpuContext':'Cpu&',
         'IMemory':'Memory&'}
TYPE = re.compile(r'\b(' + '|'.join(TYPES) + r')\b')
CAR_VISIBILITY = 'R3DCar_Visibilty__FP8Car_tObjP13DRender_tView'
CAMERA_MODE = 'Camera_GetMode__Fi'

def standalone_visibility(functions):
    """Reuse the translated integer code against an isolated replay object."""
    registers = 'Zero At V0 V1 A0 A1 A2 A3 T0 T1 T2 T3 T4 T5 T6 T7 S0 S1 S2 S3 S4 S5 S6 S7 T8 T9 K0 K1 GP SP FP RA HI LO'.split()
    index = {name: i for i,name in enumerate(registers)}
    def rewrite(body):
        body=re.sub(r'(?:if \(Pgxp_CpuTracking\) )?PgxpCpu_\w+\([^;]*\);','',body)
        body=body.replace('Interrupts_Poll(c, m);','mem.reject(); return;')
        body=body.replace('nfs4_'+CAMERA_MODE+'(c, m);','replay_camera(c, mem); if(!mem.ok())return;')
        calls=set(re.findall(r'\b(\w+)\(',body))-{'if','while','sizeof','int','int64_t','int16_t','u32','u16',
                'ReadU32','ReadU16','ReadU8','WriteU32','WriteU16','reject','replay_camera','ok'}
        if calls:raise ValueError('Unexpected call in isolated car visibility: '+', '.join(sorted(calls)))
        body=re.sub(r'\bc\.(\w+)\s*=(?!=)\s*([^;]*);',lambda m:
                    f'mem.assign(c, &Cpu::{m[1]}, {index[m[1]]}, {m[2]});',body)
        return re.sub(r'\bc\.(\w+)',lambda m:f'mem.read(c.{m[1]}, {index[m[1]]})',body)
    body=functions[CAR_VISIBILITY]
    start='        c.A0 = mem.ReadU32((c.S3 + 0x4u));'
    end='        c.RA = mem.ReadU32((c.SP + 0x68u));'
    begin=body.index(start)
    finish=body.index(end,begin)
    setup=('c.SP = c.SP - 0x70u;', 'c.S1 = c.A0;', 'c.S3 = c.A1;',
           'c.V0 = 0x80110000u;', 'c.S0 = c.V0 + 0x570u;')
    if any(line not in body[:begin] for line in setup):
        raise ValueError('Car visibility register setup changed')
    saved=('S0','S1','S2','S3','S4','S5','RA')
    for i,reg in enumerate(saved):
        address=f'(c.SP + 0x{0x50+4*i:X}u)'
        if (f'mem.WriteU32({address}, c.{reg});' not in body[:begin] or
            f'c.{reg} = mem.ReadU32({address});' not in body[finish:]):
            raise ValueError('Car visibility saved register layout changed')
    body=body[begin:finish]
    return (
        'static void replay_camera(Cpu& c, VisibilityReplay& mem){\n'+
        rewrite(functions[CAMERA_MODE].replace('        auto& mem = m;\n',''))+'\n}\n'+
        'static void replay_visibility(Cpu& c, VisibilityReplay& mem){\n'+rewrite(body)+'\n}\n'
    )

def cpp_types(text):
    text = text.replace('Action<CpuContext, IMemory>', 'GameFunction')
    text = TYPE.sub(lambda m: TYPES[m[1]], text)
    text = re.sub(r'\bref (\w+) (\w+)', r'\1& \2', text)
    return re.sub(r'(?<![\w.])(\d+)f\b', r'\1.0f', text)

def write(path, content):
    if not path.exists() or path.read_text(encoding='utf-8') != content:
        path.write_text(content, encoding='utf-8')

def bios_constants(output):
    lines=['#pragma once','#include "runtime.hpp"','namespace nfs4vita {',
           'inline bool bios_constant(u32 vector,Cpu& c) {','switch((vector<<8)|c.T1){']
    for table,vector in [('A',0xa0),('B',0xb0),('C',0xc0)]:
        s=(RUNTIME/'Bios'/('Bios'+table+'.cs')).read_text().split('void Dispatch(',1)[1]
        for match in re.finditer(r'^((?:            case 0x[0-9A-Fa-f]+:\s*\n)*'
                                 r'            case 0x[0-9A-Fa-f]+:) (?:c\.V0 = (0x[\dA-Fa-f]+u|\d+u); )?break;$',s,re.M):
            for ident in re.findall(r'case (0x\w+):',match[1]):
                lines.append(f'case 0x{(vector<<8)|int(ident,16):04x}:')
            if match[2]:lines.append('    c.V0='+match[2]+';')
            lines.append('    return true;')
    lines.extend(['default:return false;','}','}'])
    a=(RUNTIME/'Bios/BiosA.cs').read_text()
    funcs=a[a.index('private static uint BRand()'):a.index('private static int BAtoi(')]
    boot=(ROOT/'Program.cs').read_text(encoding='utf-8')
    initial=re.search(r'const uint InitialRandomWord\s*=\s*(0x[0-9a-fA-F]+u);',boot)[1]
    lines.extend(['namespace bios_libc {',f'static u32 _randSeed={initial}, _strtokPtr=0;',
                  cpp_types(funcs.replace('private static ','static ').replace('unchecked((uint)-1)','0xffffffffu')),
                  'inline bool dispatch(Cpu& c,Memory& m){switch(c.T1){'])
    for case,stmt in re.findall(r'case (0x\w+): (.*?); break;',a):
        if re.fullmatch(r'(?:c\.V0 = )?B(?:Str|Mem|Rand)\w*\(.*\)|_randSeed = c\.A0',stmt) and 'BStrto' not in stmt.replace('BStrtok',''):
            lines.append(f'case {case}: '+cpp_types(stmt)+';return true;')
    lines.extend(['default:return false;','}}','}','}'])
    write(output/'bios_constants.hpp','\n'.join(lines)+'\n')

# A MIPS load evaluates the effective address before writing its destination.
# Retain it across both the integer read and its shadow read when the base aliases.
LOAD_SHADOW = re.compile(r'(c\.\w+) = ([^;]*?mem\.ReadU(?:16|32)\(([^;]*?)\))([^;]*); if \(Pgxp_CpuTracking\) (PgxpCpu_L[hw]\(\d+, )(.+?), (c\.\w+)\);')
def capture_load_address(match):
    dest, read, address, suffix, hook, repeated, value = match.groups()
    if dest != value or not re.search(re.escape(dest)+r'\b', repeated):
        return match[0]
    # Casts can wrap the read, so use the repeated address from the shadow hook.
    call = read + suffix
    target = '(' + repeated + ')'
    if target not in call: raise ValueError('Shadow load has different addresses: '+match[0])
    return '{ const u32 load_address = '+repeated+'; '+dest+' = '+call.replace(target,'(load_address)',1)+'; '+hook+'load_address, '+dest+'); }'

def driving_controls(body):
    # S2 advances before dispatch on some reads. Capture the original slot
    # and let Input_Update keep ownership of edges and the replay buffer.
    device='        nfs4_Device_Update__Fv(c, m);'
    read='        c.A0 = mem.ReadU32(c.S2);'
    dispatch='        Dispatcher_Call(c, m, c.V0);'
    finish='        L8009DAD4: ;'
    if any(body.count(a)!=n for a,n in ((device,1),(read,18),(dispatch,18),(finish,1))):
        raise ValueError('Input_Update device or action layout changed')
    body=body.replace(device,device+'\n        const auto drive=DrivingControls::capture(mem);\n        u32 drive_slot=0;')
    body=body.replace(read,'        drive_slot=c.S2;\n'+read)
    body=body.replace(dispatch,dispatch+'\n        c.V0=drive.button(mem,drive_slot,c.V0);')
    return body.replace(finish,finish+'\n        drive.pedals(mem,c.FP,c.S4);')

def vita_source(source):
    """Select non-desktop branches, including guards without an else."""
    parents = []
    output = []
    active = True
    for line in source.splitlines(keepends=True):
        directive = line.strip()
        if directive == '#if NFS4_DESKTOP_RENDERER':
            parents.append(active)
            active = False
        elif directive == '#else':
            active = parents[-1]
        elif directive == '#endif':
            active = parents.pop()
        elif directive.startswith('#'):
            raise ValueError('Unsupported game directive: ' + directive)
        elif active:
            output.append(line)
    if parents:
        raise ValueError('Unterminated desktop guard')
    return ''.join(output)

def translate(output,projected=False,direct=False,vehicle_jobs=False,independent=False,part_transforms=False):
    if vehicle_jobs and not (direct and projected):
        raise ValueError('Vehicle jobs require the direct projected build')
    from direct_source import direct_source
    output.mkdir(parents=True, exist_ok=True)
    bios_constants(output)
    sources = {}
    for module in MODULES:
        source=(ROOT / 'generated' / (module+'.cs')).read_text(encoding='utf-8')
        sources[module]=direct_source(ROOT,module,source) if direct else vita_source(source)
    wide_mesh_projection='TrackGeometry.ProjectMeshCorner(' in sources['nfs4']
    profile_names = ["runtime"]
    declarations = ['void ResetProjectionPass();','bool store_fifo_triangle(Memory&,u32,unsigned);','bool ProjectRoadQuad(Cpu&,Memory&,int&,float);',
                    'bool ProjectRoadQuad(Cpu&,Memory&,int&,float,float);',
                    'void ProjectRoadQuadReference(Cpu&,Memory&,int&,float);',
                    'bool TryScalarDivide(Cpu&,Memory&);','void DivideReference(Cpu&,Memory&);',
                    'bool TryMatrixProducts(Cpu&,Memory&);','void MatrixProductsReference(Cpu&,Memory&);']
    if wide_mesh_projection:
        declarations.append('bool ProjectWideRoadQuad(Cpu&,Memory&,int&,float);')
    if projected:declarations.append('bool build_order_packet(Memory&,u32,u32,u32,unsigned,u32,u32&,u32&,u32&);')
    tables = []
    units = []
    calls = defaultdict(set)
    visibility_functions={}
    vehicle_sources={}
    for module, source in sources.items():
        functions = []
        names = set()
        def lower(match):
            cls, name = match.groups()
            calls[cls].add(name)
            return cls+'_'+name
        for name, block, expression in METHOD.findall(source):
            helper_definition=''
            body = block or ('\n        '+expression)
            body = body.replace('var mem = (PSMemory)m;', 'auto& mem = m;')
            body = body.replace('int.MinValue','INT32_MIN')
            body = body.replace('uint.MaxValue','UINT32_MAX')
            # This menu patch declares temporary locals between branch labels.
            # Keep their lifetime inside the inserted C# block when lowering it.
            body = re.sub(r'(        int labelWidth = [^\n]+;\n'
                          r'        if \(labelWidth [^\n]+\)\n'
                          r'            c\.S6 = \(uint\)Math\.Clamp\([^\n]+\);)',
                          r'        {\n\1\n        }',body)
            body = body.replace('Math.Clamp(', 'std::clamp(')
            body = re.sub(r'\bnfs4_(main|front|nfs4)\.(\w+)',r'\1_\2',body)
            body = QUALIFIED.sub(lower, body)
            body = cpp_types(body).replace('ref corner','corner')
            body = body.replace('Display_MenuModelFrame = true;', 'Display_MenuModelFrame = true; ResetProjectionPass();')
            if vehicle_jobs and module=='nfs4':vehicle_sources[name]=body
            body = LOAD_SHADOW.sub(capture_load_address,body)
            if module=='nfs4' and name=='Input_Update__Fv':body=driving_controls(body)
            if module=='nfs4' and name=='iSNDstreamreleasecallback':
                body='        if(!can_release_stream(m,c.A0))return;\n'+body
            if direct and module=='nfs4' and name=='iSNDleaveaudio':
                # The poll at the loop head can run an interrupt that drains
                # pending audio ticks in a nested leave. Recheck the reloaded
                # count before decrementing it. Zero would wrap to 65535 and
                # replay minutes of 100 Hz callbacks in a single frame.
                edge='        L800EAF14: ;\n        Interrupts_Poll(c, m);\n'
                if body.count(edge)!=1 or body.count('L800EAF3C: ;')!=1:
                    raise ValueError('Audio tick drain loop changed')
                pos=body.index(edge)+len(edge)
                end=body.index('\n',pos)
                if 'c.V0 = mem.ReadU16((c.S0 + 0xB2u))' not in body[pos:end]:
                    raise ValueError('Audio tick count no longer reloaded after poll')
                body=body[:end]+'\n        if (c.V0 == 0u) goto L800EAF3C;'+body[end:]
            if direct and module=='nfs4' and name=='iSNDpacketserve':
                # S1 is the estimated position in samples, just before the
                # unsigned ring subtraction against the last serviced block.
                compare='        { auto _s = c.S1; auto _t = c.A2; c.V0 = (int)_s < (int)_t'
                if body.count(compare)!=1:
                    raise ValueError('Music packet cursor comparison changed')
                body=body.replace(compare,
                    '#ifdef __SWITCH__\n'
                    '        u32 switch_music_cursor(u32,u32);\n'
                    '        c.S1 = switch_music_cursor(c.S1,mem.ReadU32(c.S0 + 0xCu));\n'
                    '#endif\n'+compare)
            if direct and module=='nfs4' and name=='Newton_DoPostBarrierCollisionHandling__FP13BO_tNewtonObjG8coorddef':
                body='        void observe_barrier(Memory&,u32); observe_barrier(m,c.A0);\n'+body
            if direct and module=='front' and name=='Draw__9tMenuNFS4':
                body='        void wheel_test_menu(Memory&,u32); wheel_test_menu(m,c.A0);\n'+body
            if direct and module=='front' and name=='Initialize__16tScreenCarSelect':
                if body.count('        return;')!=1:
                    raise ValueError('Car selection exit changed')
                body=('#ifdef __SWITCH__\n'
                      '        void switch_checkpoint(const char*,...); u32 vblank_count();\n'
                      '        switch_checkpoint("Car select init begin field %u",vblank_count());\n'
                      '#endif\n'+body.replace('        return;',
                      '#ifdef __SWITCH__\n'
                      '        switch_checkpoint("Car select init end field %u",vblank_count());\n'
                      '#endif\n        return;'))
            if direct and module=='front' and name=='GenericMenuSaveGame__Fi':
                if body.count('return;')!=1:
                    raise ValueError('Save menu exit changed')
                body=('        void card_menu_event(bool,u32); card_menu_event(true,c.A0);\n'
                      +body.replace('return;', 'card_menu_event(false,c.V0); return;'))
            if direct and module=='front' and name=='Front_InitTraffic__FR9tFEStream':
                body='        void test_traffic_models(Memory&,u32); test_traffic_models(m,c.A0);\n'+body
            if direct and module=='front' and name=='Front_AppendPlayerCarData__FPiR9tFEStream':
                body='        void impact_test_upgrades(Memory&,u32); impact_test_upgrades(m,c.A1);\n'+body
            if direct and module=='front' and name=='Front_BuildStream__FPi':
                call='front_Front_InitPlayerCars__FR9tFEStream(c, m);'
                if body.count(call)!=1:raise ValueError('Player car selection hook changed')
                body=body.replace(call,'void impact_test_selection(Memory&,bool); impact_test_selection(m,true);\n        '
                                  +call+'\n        impact_test_selection(m,false);')
            # Choose weather before the game loads the SPLT and spray pixmaps.
            if module=='nfs4' and name=='Render_InitTrackRender__Fv':
                body='        void prepare_test_track(Memory&); prepare_test_track(m);\n'+body
            if module=='nfs4' and name=='func_800B9FD0':
                original='nfs4_sprintf(c, m);'
                assert body.count(original)==1
                body=body.replace(original,original+'\n        void trace_track_path(Memory&,u32); trace_track_path(m,c.S0);')
            if projected and module=='nfs4' and name.startswith(('DrawW_AddSubdividPrimGT3__','DrawW_AddSubdividPrimGT4__')):
                quad=name.startswith('DrawW_AddSubdividPrimGT4__')
                flag=str(quad).lower()
                hook=f'TrackGeometry_PrepareFace(c, m, {flag});'
                assert body.count(hook)==1
                reference=body.split(hook)[1]
                assert reference.count('PgxpCpu_Sw(')==(8 if quad else 6) and 'goto ' not in reference
                helper_definition=f'void RoadFace{4 if quad else 3}Reference(Cpu& c,Memory& m){{auto& mem=m;\n'+reference+'}\n'
                body=body.replace(hook,hook+f'\n        bool emit_road_face(Cpu&,Memory&,bool); if(emit_road_face(c,m,{flag}))return;')
            if independent and module=='nfs4' and name in (
                    'Flare_OctFlare__FPli','Flare_OctFlareSpikes__FPli','func_800CD3F4','func_800CD5C8'):
                if body.count('Gte_Rtps(12, false);') not in (6,8,12):
                    raise ValueError('Lamp projection sequence changed')
                body=body.replace('Gte_Rtps(12, false);','geometry::project_lamp_vertex();')
            if projected and module=='nfs4' and name.startswith('DrawW_SubdividFacet__'):
                assert body.count('Gte_Rtps(12, false);')==5
                body=body.replace('Gte_Rtps(12, false);','geometry::project_subdivision_midpoint();')
                first=body.index('        nfs4_DrawW_DivVertice__')
                last=body.index('        L800C6458: ;',first)
                block=body[first:last]
                assert block.count('nfs4_DrawW_DivVertice__')==5 and 'Interrupts_Poll' not in block
                body=(body[:first]+'        bool project_road_cell(Cpu&,Memory&);\n'
                      '        if(project_road_cell(c,m))goto L800C6458;\n'+body[first:])
                start=body.index('        c.V0 = (u32)(int16_t)mem.ReadU16((c.S1 + 0x8u));')
                label=body.index('        L800C6214: ;',start)
                end=body.index('\n',body.index('c.V0 = 0x80120000u;',label))
                setup=body[start:end]
                assert 'Interrupts_Poll' not in setup and setup.count('L800C6914;')==5
                split=body.index('        c.S4 = mem.ReadU16((c.SP + 0x38u));',end)
                lod=body[end:split]
                assert lod.count('nfs4_DrawW_CalcSubdivision__')==1
                assert lod.count('goto L800C67EC;')==1 and 'Interrupts_Poll' not in lod
                body=(body[:start]+'        int prepare_road_subdivision(Cpu&,Memory&);\n'
                      '        if(const int choice=prepare_road_subdivision(c,m); choice>=0){\n'
                      '            if(choice==0)goto L800C67EC;\n'
                      '            goto SplitRoadFacet;\n'
                      '        }\n'+body[start:split]+'        SplitRoadFacet: ;\n'+body[split:])
                # A subdivision frame saves ten consecutive words and two
                # arguments. Keep the original instructions for tagged frames.
                prologue=body.index('        { auto _v = c.SP; c.SP = c.SP - 0x78u;')
                setup=body.index('        int prepare_road_subdivision(',prologue)
                saves=body[prologue:setup]
                assert saves.count('mem.WriteU32(')==12 and saves.count('PgxpCpu_Move(')==2
                assert 'goto ' not in saves and 'Interrupts_Poll' not in saves
                body=(body[:prologue]+'        bool enter_road_subdivision(Cpu&,Memory&);\n'
                      '        if(!enter_road_subdivision(c,m)){\n'+saves+'        }\n'+body[setup:])
                exit_label=body.index('        L800C6914: ;\n')+len('        L800C6914: ;\n')
                restore=body[exit_label:]
                assert restore.count('mem.ReadU32(')==10 and restore.count('return;')==1
                assert 'goto ' not in restore and 'Interrupts_Poll' not in restore
                body=(body[:exit_label]+'        bool leave_road_subdivision(Cpu&,Memory&);\n'
                      '        if(leave_road_subdivision(c,m))return;\n'+restore)
            if projected and module=='nfs4' and name.startswith('DrawW_DivVertice__'):
                hook='TrackGeometry_Midpoint(c.A0, c.A1, c.A2);'
                assert body.count(hook)==1
                reference=body.split(hook)[1]
                helper_definition='void RoadVertexMidpointReference(Cpu& c,Memory& m){auto& mem=m;\n'+reference+'}\n'
                body=body.replace(hook,hook+'\n        bool interpolate_road_vertex(Cpu&,Memory&);\n        if(interpolate_road_vertex(c,m))return;')
            if projected and module=='nfs4' and (name.startswith(('DrawC_Prim__','DrawC_PrimMenu__')) or name=='func_800C22E0'):
                # These original loops expand packed positions or generate reflection UVs.
                if name.startswith('DrawC_Prim__'):
                    loops=(('800C0B9C','T2','T3',10,True),('800C0D3C','T2','T1',10,False))
                elif name.startswith('DrawC_PrimMenu__'):
                    loops=(('800C40E8','T8','T2',24,True),('800C4288','T8','T1',24,False))
                else:
                    loops=(('800C23CC','S2','T2',18,True),)
                for label,count,sentinel,reg,normals in loops:
                    pos=body.index(f'        L{label}: ;')+len(f'        L{label}: ;')
                    block=body[pos:body.index(f'goto L{label};',pos)]
                    assert block.count('Interrupts_Poll(')==1 and block.count('mem.ReadU16(')==3
                    assert f'if (c.{count} == c.{sentinel})' in block
                    assert block.count('Gte_MvmvaOp(12, false, 0, 0, 0);')==int(normals)
                    if label in ('800C0B9C','800C0D3C'):
                        end=body.index(f'goto L{label};',pos)+len(f'goto L{label};')
                        exit_label='800C0C0C' if normals else '800C0D74'
                        reference=body[pos:end].replace(f'goto L{exit_label};','return;')
                        suffix='Normals' if normals else 'Positions'
                        helper_definition+=f'void Model{suffix}Reference(Cpu& c,Memory& m){{auto& mem=m; L{label}: ;\n'+reference+'\n}\n'
                    body=body[:pos]+f'\n        geometry::model_vertices(c,m,c.{count},c.{sentinel},{reg},{str(normals).lower()});'+body[pos:]
            if projected and module=='nfs4' and name.startswith(('DrawC_Prim__','DrawC_PrimMenu__')):
                # Three consecutive SWC2 instructions export the projected triangle
                # straight from the GTE FIFO to a packet or the car draw cache.
                lines=body.splitlines(keepends=True)
                stores=re.compile(r'\s*\{ auto _sw = Gte_Read\((\d+)\); mem.WriteU32\(\(c\.(\w+) \+ (0x[\dA-F]+)u\), _sw\); PgxpCpu_Swc2\(\1, \(c\.\2 \+ \3u\), _sw\); \}\s*')
                triples=0
                for i in range(len(lines)-2):
                    match=[stores.fullmatch(line) for line in lines[i:i+3]]
                    if not all(match) or [int(m[1]) for m in match]!=[12,13,14] or len({m[2] for m in match})!=1:continue
                    first,middle,last=(int(m[3],16) for m in match)
                    stride=middle-first
                    if stride not in (4,8,12) or last-middle!=stride:continue
                    lines[i]=f'        if(!store_fifo_triangle(m,c.{match[0][2]}+{first}u,{stride})){{\n'+lines[i]
                    lines[i+2]+='        }\n'
                    triples+=1
                if name.startswith('DrawC_Prim__'):assert triples==6
                body=''.join(lines)
            if direct and projected and independent and (module,name)==('nfs4','func_800C47B4'):
                first='        Gte_WriteControl(7, c.T6);\n'
                last='        Gte_Rtpt(12, false, 0.25f);\n'
                i=body.index(first)+len(first)
                j=body.index(last,i)+len(last)
                span=body[i:j]
                if (span.count('mem.WriteU16(')!=9 or span.count('PgxpCpu_Lwc2(')!=6 or
                        'Interrupts_Poll(' in span or 'goto ' in span or
                        not all('c.'+reg+' << 1' in span for reg in ('V1','A1','A2'))):
                    raise ValueError('Menu light projection changed')
                body=body[:i]+'        if(!direct::load_preview_halo(c,m)){\n'+span+'        }\n'+body[j:]
            if projected and module=='nfs4' and name.startswith('DrawC_PrimMenu__'):
                if direct:
                    label='        L800C42D4: ;'
                    assert body.count(label)==1
                    # Start another batch after a poll replenishes the
                    # interrupt budget midway through a large mesh.
                    body=body.replace(label,
                        '#ifdef NFS4_INDEPENDENT_SIM\n        direct::batch_menu_faces(c,m);\n#endif\n'+label+
                        '\n#ifdef NFS4_INDEPENDENT_SIM\n'
                        '        if(c.T8>=18 && poll_countdown>=2016)direct::batch_menu_faces(c,m);\n#endif')
                # The turntable has its own register allocation and uses
                # zero world scale. Keep the original tagged and clipped path.
                start=body.index('        c.V0 = mem.ReadU32((c.S3 + 0x18u));',body.index('        L800C42D8: ;'))
                end=body.index('        Gte_Nclip();',start)
                block=body[start:end]
                assert block.count('Gte_Rtpt(12, false);')==1 and block.count('Gte_Write(')==6
                assert 'c.T0 = _s + _t;' in block and 'c.T8 = c.T8 + 0x1u;' in block
                fast="""        {geometry::ModelFace face;
        if(!Display_RaceActive && c.S1==0x1f800000u &&
           !(projection_tags::regs.general&0x3020000u) &&
           geometry::project_menu_face(m,c.S3,c.T9,face)){
            c.V0=1;c.V1=face.limit;c.T0=face.record;
            c.T2=face.vertex[0];c.T1=face.vertex[1];c.A2=face.vertex[2];
            projection_tags::regs.general&=~0x74cu;
            goto ProjectedMenuFace;
        }}
"""
                body=body[:start]+fast+block+"""        goto OriginalMenuClip;
        ProjectedMenuFace: ;
        {bool car_face_winding(Memory&,u32,u32&,u32&);
        if(car_face_winding(m,c.S1,c.V0,c.V1)){
            if(int32_t(c.V1)<=0){--c.T8;goto L800C42D8;}
            goto VisibleMenuFace;
        }}
"""+body[end:]
                start=body.index('        Gte_Nclip();',start)
                body=body[:start]+'        OriginalMenuClip: ;\n'+body[start:]
                visible=body.index('        if(!store_fifo_triangle(',start)
                body=body[:visible]+'        VisibleMenuFace: ;\n'+body[visible:]
            if projected and module=='nfs4' and name.startswith('DrawC_Prim__'):
                # Only match the six consecutive architectural loads and RTPT.
                # Other COP2 modes and non-canonical inputs keep the normal path.
                lines=body.splitlines(keepends=True)
                replaced=0
                for i,line in enumerate(lines):
                    if 'Gte_Rtpt(12, false, 0.25f);' not in line or i<6:continue
                    inputs=[]
                    for j,load in enumerate(lines[i-6:i]):
                        m=re.search(r'auto _lw = mem.ReadU32\(\(c\.(\w+) \+ 0x(D0|D4)u\)\); Gte_Write\((\d), _lw\);',load)
                        if not m or int(m[3])!=j or m[2]!=('D4' if j&1 else 'D0'):break
                        inputs.append(m[1])
                    if len(inputs)!=6 or inputs[::2]!=inputs[1::2]:continue
                    args=','.join('c.'+reg+'+0xd0u' for reg in inputs[::2])
                    lines[i-6]='        if(!geometry::load_car_triangle(m,'+args+')){\n'+lines[i-6]
                    lines[i]+='        }\n'
                    replaced+=1
                assert replaced==5
                body=''.join(lines)
                modes=[('800C0DD0','T1',9,'A3',7,('A2','A1','A0'),(6,5,4)),
                       ('800C0FD8','T1',9,'T0',8,('A2','A1','A0'),(6,5,4)),
                       ('800C11FC','T3',11,'A2',6,('T1','T0','A3'),(9,8,7)),
                       ('800C1678','T3',11,'T0',8,('A2','A1','A0'),(6,5,4)),
                       ('800C19F0','S2',18,'T0',8,('T9','T8','T3'),(25,24,11))]
                for loop,cursor,cursor_reg,record,record_reg,vertices,vertex_regs in modes:
                    start=body.index('        c.V0 = mem.ReadU32((c.S5 + 0x18u));',body.index(f'        L{loop}: ;'))
                    end=body.index('        Gte_Nclip();',start)
                    block=body[start:end]
                    assert block.count('if(!geometry::load_car_triangle')==1
                    assert f'c.{record} = _s + _t;' in block and 'c.T2 = c.T2 + 0x1u;' in block
                    input_mask=(1<<17)|(1<<10)|(1<<cursor_reg)
                    output_mask=sum(1<<i for i in (2,3,record_reg,*vertex_regs))
                    assign=''.join(f'c.{reg}=face.vertex[{i}];' for i,reg in enumerate(vertices))
                    fast=(f'        {{geometry::ModelFace face;\n'
                          f'        if(c.S1==0x1f800000u && !(projection_tags::regs.general&0x{input_mask:x}u) &&\n'
                          f'           geometry::project_model_face(m,c.S5,c.{cursor},face,c.T2)){{\n'
                          f'            c.V0=1;c.V1=face.limit;c.{record}=face.record;{assign}\n'
                          f'            projection_tags::regs.general&=~0x{output_mask:x}u;goto Projected{loop};\n'
                          '        }}\n')
                    body=body[:start]+fast+block+f'        Projected{loop}: ;\n'+body[end:]
                    start=body.index('        Gte_Nclip();',start+len(fast)+len(block))
                    advance=body.index('c.T2 = c.T2 + 0x1u;',start)
                    end=body.index('\n',advance)
                    side=body[start:end]
                    assert side.count('Gte_Nclip();')==1 and side.count('mem.WriteU32(')==1
                    assert side.count('mem.ReadU32(')==2 and f'goto L{loop};' in side
                    assert side.count('c.T2 = c.T2 - 0x1u;')==2
                    fast=(f'        {{bool car_face_winding(Memory&,u32,u32&,u32&);\n'
                          f'        if(car_face_winding(m,c.S1,c.V0,c.V1)){{\n'
                          f'            if(int32_t(c.V1)<=0){{--c.T2;goto L{loop};}}\n'
                          f'            goto Visible{loop};\n        }}}}\n')
                    body=body[:start]+fast+side+f'\n        Visible{loop}: ;'+body[end:]
            if module=='nfs4' and name=='DrawW_DrawQuad__FP25Draw_tGiveShelbyMoreCacheP8Trk_Quad':
                if projected:
                    start=body.index('        { auto _sw = Gte_Read(12); mem.WriteU32(c.A0,')
                    end=body.index('\n',body.index('PgxpCpu_Swc2(14, c.V0',start))
                    fifo=body[start:end]
                    assert fifo.count('Gte_Read(')==3 and fifo.count('mem.WriteU32(')==3 and fifo.count('\n')==2
                    body=body[:start]+'        if(!store_fifo_triangle(m,c.A0,4)){\n'+fifo+'\n        }'+body[end:]
                    start=body.index('        L800C77C8: ;')+len('        L800C77C8: ;')
                    end=body.index('        c.V0 = mem.ReadU8((c.S0 + 0x106u));',start)
                    copy=body[start:end]
                    assert copy.count('mem.ReadU32(')==4 and copy.count('mem.WriteU32(')==4
                    body=(body[:start]+'\n        bool copy_road_positions(Cpu&,Memory&);\n        if(!copy_road_positions(c,m)){'+copy+
                          '        }\n        void capture_direct_road(u32); capture_direct_road(c.S1);\n'+body[end:])
                start=body.index('        c.V0 = mem.ReadU8((c.T4 + 0x3u));')
                end=body.index('        c.V1 = mem.ReadU32((c.S0 + 0xC8u));',start)
                reference=body[start:end]
                biases=re.findall(r'TrackGeometry_ProjectCorner\(corner, worldScale(?:, ([^();]+))?\);',reference)
                wide=reference.count('TrackGeometry_ProjectMeshCorner(corner, worldScale, localXY, localZ);')==4
                if (not wide and (len(biases)!=4 or len(set(biases))!=1)) or 'goto ' in reference:
                    raise ValueError('Unexpected track quad projection sequence')
                functions.append('void ProjectRoadQuadReference(Cpu& c,Memory& m,int& corner,float worldScale){\n'
                                 '        auto& mem=m;\n'+('        u32 localXY,localZ;\n' if wide else '')+reference+'}\n')
                visible=body.index('        L800C7548: ;',end)
                culling=body[end:visible].replace('goto L800C7BA0;', 'return true;').replace('goto L800C7548;', 'return false;')
                assert 'L800C74A8: ;' in culling and 'L800C7508: ;' in culling
                functions[-1]+='\nbool RoadQuadCullReference(Cpu& c,Memory& m){auto& mem=m;\n'+culling+'return false;}\n'
                bias_argument=','+biases[0] if biases and biases[0] else ''
                projector='ProjectWideRoadQuad' if wide else 'ProjectRoadQuad'
                fast_projection=('''#ifdef NFS4_PROJECTED_PRECISION
        if('''+projector+'''(c,m,corner,worldScale''' + bias_argument + ''')){
            bool road_quad_rejected(Cpu&,Memory&);
            if(road_quad_rejected(c,m))goto L800C7BA0;
            goto L800C7548;
        }
#endif
''')
                body=body[:start]+fast_projection+'        ProjectRoadQuadReference(c,m,corner,worldScale);\n'+body[end:]
                if projected:
                    start=body.index('        c.V0 = mem.ReadU32((c.S0 + 0xFCu));',body.index('        L800C7634: ;'))
                    end=body.index('        L800C76C8: ;',start)
                    reference=body[start:end]
                    assert reference.count('mem.WriteU32((c.S0 + 0x94u), c.S3)')==2
                    functions[-1]+='\nvoid RoadMaterialOrderReference(Cpu& c,Memory& m){auto& mem=m;\n'+reference.replace('goto L800C76C8;','return;')+'}\n'
                    body=body[:start]+'        bool select_road_material(Cpu&,Memory&);\n        if(select_road_material(c,m))goto L800C76C8;\n'+body[start:]
                    start=body.index('        L800C7944: ;')+len('        L800C7944: ;')
                    end=body.index('        L800C79DC: ;',start)
                    finish=body[start:end]
                    assert finish.count('mem.WriteU32((c.S1 + 0x30u), c.A1)')==2
                    functions[-1]+='\nvoid RoadTextureReference(Cpu& c,Memory& m){auto& mem=m;\n'+finish.replace('goto L800C79DC;','return;')+'}\n'
                    body=body[:start]+'\n        bool write_road_texture(Cpu&,Memory&);\n        if(write_road_texture(c,m))goto L800C79DC;'+body[start:]
                shade_start=body.index('        L800C7820: ;')+len('        L800C7820: ;')
                shade_end=body.index('        L800C7944: ;',shade_start)
                shade=body[shade_start:shade_end].replace('goto L800C7944;', 'return;')
                assert shade.count('Gte_Dpcs(')==2 and shade.count('Gte_Dpct(')==1
                functions[-1]+='\nvoid RoadShadingReference(Cpu& c,Memory& m){auto& mem=m;\n'+shade+'}\n'
                body=body[:shade_start]+"""
#ifdef NFS4_PROJECTED_PRECISION
        bool shade_road(Cpu&,Memory&);
        if(!shade_road(c,m))
#endif
            RoadShadingReference(c,m);
"""+body[shade_end:]
                if projected:
                    label='        L800C77C8: ;'
                    start=body.index(label)+len(label)
                    end=body.index('        L800C79DC: ;',start)
                    reference=body[start:end]
                    targets=set(re.findall(r'goto (\w+);',reference))
                    assert targets-set(re.findall(r'(\w+): ;',reference))=={'L800C79DC'}
                    # Compare the accelerated palette lookup against the guest
                    # instructions, including their original end registers.
                    texture_fast='        if(write_road_texture(c,m))goto L800C79DC;\n'
                    assert reference.count(texture_fast)==1
                    reference=reference.replace(texture_fast,'')
                    functions[-1]+='#ifdef NFS4_DRAW_PACKET_VERIFY\nvoid RoadDirectPacketReference(Cpu& c,Memory& m){auto& mem=m;\n'
                    functions[-1]+=reference.replace('goto L800C79DC;','return;')+'}\n#endif\n'
                    body=body[:start]+'\n        if(defer_direct_road(c,m))goto L800C79DC;'+body[start:]
            if direct and module=='nfs4' and name=='fixedmult':
                if body.count('PgxpCpu_Mult(')!=1 or 'c.V0 = _s | _t;' not in body:
                    raise ValueError('Fixed-point product changed')
                helper_definition+='void FixedMultiplyReference(Cpu& c,Memory& m){\n'+body+'}\n'
                body=('        bool scalar_fixed_product(Cpu&);\n'
                      '        if(!scalar_fixed_product(c))FixedMultiplyReference(c,m);\n')
            if direct and module=='nfs4' and name=='transform':
                start=body.index('        c.A0 = mem.ReadU32(c.S2);')
                end=body.index('        c.V1 = mem.ReadU32((c.SP + 0x10u));',start)
                original=body[start:end]
                if original.count('nfs4_fixedmult(c, m);')!=9 or 'Interrupts_Poll' in original:
                    raise ValueError('Vector transform changed')
                helper_definition+='void VectorProductsReference(Cpu& c,Memory& m){auto& mem=m;\n'+original+'}\n'
                body=body[:start]+'        bool scalar_vector_products(Cpu&,Memory&);\n        if(!scalar_vector_products(c,m))VectorProductsReference(c,m);\n'+body[end:]
            if direct and module=='nfs4' and name=='Flare_SetMatrix__FP10matrixtdef':
                start=body.index('        c.V0 = mem.ReadU32(c.A0);')
                end=body.index('        c.T4 = mem.ReadU32(c.SP);',start)
                original=body[start:end]
                if original.count('mem.WriteU16(')!=9:raise ValueError('Flare matrix changed')
                helper_definition+='void LightMatrixReference(Cpu& c,Memory& m){auto& mem=m;\n'+original+'}\n'
                body=body[:start]+'        bool scalar_light_matrix(Cpu&,Memory&);\n        if(!scalar_light_matrix(c,m))LightMatrixReference(c,m);\n'+body[end:]
            if module=='nfs4' and name=='Camera_UpdateAnimCam__Fi':
                # Override only the handoff from the intro to live driving.
                # The replay branch calls Camera_SetMode separately.
                anchor='        c.RA = 0x80082B5Cu;'
                if body.count(anchor)!=1 or 'c.A1 = mem.ReadU32((c.V0 + 0x478u));' not in body:
                    raise ValueError('Race start camera selection changed')
                body=body.replace(anchor,'''        if(apply_start_camera(mem,c.S0,c.V0+0x478u,c.A1)){
            PgxpCpu_Invalidate(5);
        }
'''+anchor)
            if module=='nfs4' and name=='Math_fasttransmult__FP10matrixtdefN20' and projected:
                start=body.index('        c.A0 = mem.ReadU32(c.T7);')
                end=body.index('        { auto _v = c.T2; c.T2 = c.T2 + 0x4u;',start)
                functions.append('void MatrixProductsReference(Cpu& c,Memory& m){auto& mem=m;\n'+body[start:end]+'}\n')
                body=body[:start]+'        if(!TryMatrixProducts(c,m))MatrixProductsReference(c,m);\n'+body[end:]
            if module=='nfs4' and name=='divu64' and projected:
                functions.append('void DivideReference(Cpu& c,Memory& m){\n'+body+'\n}\n')
                body='if(!TryScalarDivide(c,m))DivideReference(c,m);'
            if projected:
                if module=='nfs4' and (name.startswith(('DrawW_','DrawC_','Draw_', 'Horizon_', 'TrsProj_')) or
                                      (direct and name not in (CAR_VISIBILITY,CAMERA_MODE) and
                                       name.startswith(('Flare_', 'R3DCar_', 'Newton_', 'BWorldSm_', 'Camera_', 'func_800B')))):
                    body=pack_stack_runs(body)
                if module=='nfs4' and 'mem.ReadWordLeft(' in body:body=fuse_order_packets(body)
                if module=='nfs4' and (name.startswith(('DrawW_', 'DrawC_', 'TrsProj_', 'Math_fasttransmult')) or
                                      (direct and name not in (CAR_VISIBILITY,CAMERA_MODE) and
                                       name.startswith(('Camera_', 'RawFindClosest', 'Newton_', 'Car_', 'AIPhysic_',
                                                        'Collide_', 'Cars_', 'Physics_', 'BWorldSm_', 'Weather_')))):
                    body=group_arithmetic(body)
                body=simplify(body)
            if projected and module=='nfs4' and name.startswith('DrawC_Prim__'):
                loop='        L800C0D74: ;'
                begin=body.index(loop)+len(loop)
                end=body.index('        L800C2050: ;',begin)
                material=body[begin:end]
                for suffix,packet,record,loop,first,last in (
                    ('First','A1','A3','800C0DCC','800C0DD0','800C0FCC'),
                    ('Second','A3','T0','800C0FD4','800C0FD8','800C11E4'),
                ):
                    stores=f'        if(!store_fifo_triangle(m,c.{packet}+8u,8)){{'
                    start=material.index(stores,material.index(f'L{first}: ;'))
                    finish=material.index(f'        L{last}: ;',start)
                    reference=material[start:finish]
                    branches=re.findall(r'goto (\w+);',reference)
                    assert branches.count('L'+loop)==2 and not set(branches)-set(re.findall(r'(\w+): ;',reference))-{'L'+loop}
                    name_ref=f'CarTexture{suffix}Reference'
                    helper_definition+=f'#ifdef NFS4_DRAW_PACKET_VERIFY\nstatic void {name_ref}(Cpu& c,Memory& m){{\n'
                    helper_definition+='    auto& mem=m;constexpr u32 car_cache=0x1f800000u;\n'
                    helper_definition+=reference.replace(f'goto L{loop};','return;')+'}\n#endif\n'
                    flag='true' if suffix=='Second' else 'false'
                    fast=(f'        {{\n#ifdef NFS4_DRAW_PACKET_VERIFY\n        const DrawPacketAudit audit(c);\n#endif\n'
                          f'        if(Scratch&&defer_car_texture(c,m,c.{packet},c.{record},{flag})){{\n'
                          f'#ifdef NFS4_DRAW_PACKET_VERIFY\n        audit.verify(c,m,c.{packet},32,{name_ref});\n#endif\n'
                          f'            goto L{loop};\n        }}\n        }}\n')
                    material=material[:start]+fast+material[start:]
                # Only IRQ polling takes Cpu& in this region, and it restores all registers on return.
                if re.search(r'c\.S1\s*=(?!=)|&c\.S1\b',material) or set(re.findall(r'\b(\w+)\(c,\s*m',material))-{'Interrupts_Poll','defer_car_texture','verify'}:
                    raise ValueError('Car material list modifies its cache base')
                labels=set(re.findall(r'(\w+): ;',material))
                if set(re.findall(r'goto (\w+);',material))-labels!={'L800C2050'} or labels & set(re.findall(r'goto (\w+);',body[:begin])):
                    raise ValueError('Car material list has a new external branch')
                material=re.sub(r'\bc\.S1\b','car_cache',material).replace('goto L800C2050;','return;')
                helper_definition+=('template<bool Scratch> static void car_material_list(Cpu& c,Memory& m){\n'
                                    '    auto& mem=m;const u32 car_cache=Scratch?0x1f800000u:c.S1;\n'+material+'}\n')
                body=body[:begin]+'\n        if(c.S1==0x1f800000u)car_material_list<true>(c,m);else car_material_list<false>(c,m);\n'+body[end:]
            if projected and module=='nfs4':
                if direct and name=='Weather_ProcessParticles__FP13DRender_tViewiP7SVECTORPc':
                    loop='        L800E3EE0: ;'
                    if body.count(loop)!=1 or body.count('nfs4_Weather_CheckAndResetParticles__FP7SVECTOR(c, m);')!=1:
                        raise ValueError('Particle integration loop changed')
                    body=body.replace(loop,'        void advance_weather_particles(Cpu&,Memory&);\n'
                                           '        advance_weather_particles(c,m);\n'+loop)
                if direct and name=='Weather_CreateSnow__FP7SVECTOR':
                    if body.count('direct::Snow(c, m);')!=1:raise ValueError('Snow geometry changed')
                    body='        direct::Snow(c,m);\n'
                if name.startswith(('DrawC_ShadowPrim__','DrawC_DivideShadowPrim__','Draw_kCtrlSkidmark__')):
                    # Only the four projected XY words. Matrix and colour stores
                    # in these functions must keep their normal precision tags.
                    body,count=re.subn(r'PgxpCpu_Swc2\((1[234]), (c\.\w+), _sw\);',
                                       r'store_ground_projection(\1, \2, _sw);',body)
                    if count!=4:raise ValueError(f'{name}: ground projection stores changed')
                if name in (CAR_VISIBILITY,CAMERA_MODE):
                    visibility_functions[name]=body
                if name.startswith(('DrawObjectTransform__','DrawObjectSimple__')):
                    transformed='true' if name.startswith('DrawObjectTransform__') else 'false'
                    body=('        bool capture_race_object(Cpu&,Memory&,bool);\n'
                          f'        if(capture_race_object(c,m,{transformed}))return;\n'+body)
                if not direct and name.startswith('DrawW_BuildSpikeBelt__'):
                    draw='        nfs4_func_800C7BC8(c, m);'
                    if body.count(draw)!=1:raise ValueError('Spike belt draw changed')
                    body=body.replace(draw,'        void draw_spike_belt(Cpu&,Memory&);\n        draw_spike_belt(c,m);')
                if name=='BWorld_OnyxBuildFacets__FP13DRender_tView':
                    select='        nfs4_func_8007E71C(c, m);'
                    if body.count(select)!=1:raise ValueError('World chunk selection changed')
                    effects=body.replace(select,'        c.V0 = mem.ReadU32(c.GP + 0x260u);')
                    for draw in ('DrawW_DoTrough__FP13DRender_tViewP11tBuildEntry',
                                 'DrawW_DoLines__FP13DRender_tViewP11tBuildEntryP11Draw_DCache'):
                        call=f'        nfs4_{draw}(c, m);'
                        if effects.count(call)!=1:raise ValueError('World effects entry points changed')
                        effects=effects.replace(call,'')
                    helper_definition+='void build_race_world_effects(Cpu& c,Memory& m){\n'+effects+'\n}\n'
                if name=='func_800B2E30':
                    effects=body
                    if direct:
                        loop='        L800B3010: ;'
                        first=effects.index(loop)
                        visible=effects.index('        c.T2 = mem.ReadU32((c.SP + 0x34u));',first)
                        header=effects[first:visible]
                        if header.count('goto L800B333C;')!=2 or header.count('Interrupts_Poll(')!=1:
                            raise ValueError('Car part selection changed')
                        effects=(effects[:first]+loop+'\n'
                            '        unsigned select_car_slot(Cpu&,Memory&);\n'
                            '        switch(select_car_slot(c,m)){\n'
                            '        case 1:goto NativeVisiblePart;\n'
                            '        case 2:goto L800B3358;\n'
                            '        }'+effects[first+len(loop):visible]+'        NativeVisiblePart: ;\n'+effects[visible:])
                    for draw in ('nfs4_func_800C22E0',
                                 'nfs4_DrawC_Prim__FP10matrixtdefP8coorddefP16Transformer_zObjP20Transformer_zOverlayiP13Draw_CarCache'):
                        call=f'        TrackGeometry_DrawCarPart(c, m, {draw});'
                        if effects.count(call)!=1:raise ValueError('Car effects entry points changed')
                        emit='direct::RenderRacePart(c,m,c.S3);' if direct else call.strip()
                        effects=effects.replace(call,'        if(!use_resident_car_part(c,m,parts))\n            '+emit)
                    helper_definition+=('bool use_resident_car_part(Cpu&,Memory&,uint64_t&);\n'
                                        'void build_race_car_effects(Cpu& c,Memory& m,uint64_t& parts){\n'+effects+'\n}\n')
                if name=='func_800B3F80':
                    world='        nfs4_BWorld_OnyxBuildFacets__FP13DRender_tView(c, m);'
                    cars='        nfs4_R3DCar_InsertAllListFacet__FP13DRender_tView(c, m);'
                    horizon='        nfs4_Hrz_BuildHorizon__FP13DRender_tView(c, m);'
                    if body.count(world)!=1 or body.count(cars)!=1 or body.count(horizon)!=1:
                        raise ValueError('World and car list entry points changed')
                    if direct:
                        body=body.replace(world,'        direct::build_world(c,m);')
                        body=body.replace(cars,'        direct::build_cars(c,m);')
                        body=body.replace(horizon,'        direct::horizon=true;\n'+horizon+'\n        direct::horizon=false;')
                    else:
                        body=body.replace(world,'        { DrawPacketScope packet_scope(m);\n'
                            '        bool prepare_race_scene(Cpu&,Memory&);\n'
                            '        void prepare_race_scene_cars(Cpu&,Memory&);\n'
                            '        const bool native_scene=prepare_race_scene(c,m);\n'
                            '        if(native_scene){\n'
                            '        void prepare_race_scene_world(Cpu&,Memory&);\n'
                            '        prepare_race_scene_world(c,m);\n'
                            '        }else{\n'
                            '        begin_car_visibility(m, c.A0);\n'+world+'\n        }')
                        body=body.replace(cars,'        if(native_scene)prepare_race_scene_cars(c,m);\n'
                            '        else {\n'+cars+'\n        end_car_visibility();\n        }\n        }')
                        body=body.replace(horizon,'        { const u32 start=native_scene?m.ReadU32(0x1f800004):0;\n'
                            +horizon+'\n        if(native_scene){\n'
                            '        void record_race_scene_horizon(u32,u32);\n'
                            '        record_race_scene_horizon(start,m.ReadU32(0x1f800004));\n        }\n        }')
                if name=='R3DCar_Instantiate3DCar__FP8Car_tObji':
                    anchor='L800AFD10: ;'
                    if body.count(anchor)!=1:raise ValueError('Rival package selection changed')
                    body=body.replace(anchor,anchor+'\n        void select_rival_model(Cpu&,Memory&);\n'
                                                    '        select_rival_model(c,m);')
                if name=='R3DCar_InsertAllListFacet__FP13DRender_tView':
                    facet='        nfs4_R3DCar_InsertCarFacetZ__FP8Car_tObjP13DRender_tView(c, m);'
                    if body.count(facet)!=1:raise ValueError('Rival detail selection changed')
                    body=body.replace(facet,'        void select_rival_detail(u32,Memory&);\n'
                                            '        select_rival_detail(c.S0,m);\n'+facet)
                    call='nfs4_'+CAR_VISIBILITY+'(c, m);'
                    if body.count(call)!=1:raise ValueError('Car visibility loop changed')
                    # Both the resident car builder and the translated list
                    # consume the same verified snapshot, when available.
                    body=body.replace(call,'if(!consume_car_visibility(c, m))'+call)
                    draw='        nfs4_func_800B2E30(c, m);'
                    if body.count(draw)!=1:raise ValueError('Car geometry and effects call changed')
                    # Direct draws keep the instance, including wheel travel, in frame.cars.
                    # Only the legacy collector needs a second pass over the selected slots.
                    collect='' if direct else (
                        '        void capture_race_car(Memory&,u32,u32,uint64_t);\n'
                        '        if(parts)capture_race_car(m,c.GP,c.S0,parts);')
                    effects=body.replace(draw,'        { uint64_t parts=0; build_race_car_effects(c,m,parts);\n'+collect+' }')
                    helper_definition+=('void build_race_cars_with_effects(Cpu& c,Memory& m){\n'
                                        '    void build_race_car_effects(Cpu&,Memory&,uint64_t&);\n'+effects+'\n}\n')
                if name in ('func_800C7BC8','func_800C7C30'):
                    strips='true' if name=='func_800C7C30' else 'false'
                    body=f'        geometry::prefetch_road_group(m, c.A0, {strips});\n'+body
            if module=='nfs4' and name in ('BWorld_OnyxBuildFacets__FP13DRender_tView','R3DCar_InsertAllListFacet__FP13DRender_tView'):
                region='World' if name.startswith('BWorld_') else 'Cars'
                body=f'    RaceWorkScope measure(RaceWork::{region});\n'+body
            if direct and module=='front' and name=='func_80034938':
                # Startup only. MCRD_restore has returned and the HID timer
                # has restarted. Keep the polls, without the physical port's
                # 1.5 s settling delay. Other users keep their full delay.
                edge='        L80034988: ;'
                wait='        { auto _v = c.V0; c.V0 = (int)c.V0 < 192 ? 1u : 0u;'
                if body.count(edge)!=1 or body.count(wait)!=1 or 'front_MCRD_restore(c, m);' not in body:
                    raise ValueError('Card restore wait changed')
                body=body.replace(wait,'''#ifdef __SWITCH__
        if(mem.ReadU32(c.SP+0x14u)==0x80027A70u && c.V0>=4u){
            c.V0=192u; PgxpCpu_Invalidate(2);
        }
#endif
'''+wait)
            if direct and module=='front' and name=='SetPads__Fv':
                # LibPad_PadGetState never connects a second emulated pad
                # on Switch. Keep the final state check and the first pad.
                edge='        L800275B4: ;'
                if body.count(edge)!=1 or '0x800275C4u' not in body:
                    raise ValueError('Menu pad detection changed')
                body=body.replace(edge,edge+'''
#ifdef __SWITCH__
        if(c.S1&0x10u){c.V1=0; PgxpCpu_Invalidate(3);}
#endif''')
            if direct and module=='front' and name=='MainLoop__14tFEApplicationP5tMenu':
                # Keep the existing two-second timeout and the audio task.
                # Finish sooner only when the actual exit cue has ended.
                start='        L8001545C: ;'
                again='        goto L80015464;'
                if body.count(start)!=1 or body.count(again)!=1 or 'L8001548C: ;' not in body:
                    raise ValueError('Menu confirmation sound loop changed')
                body=body.replace(start,start+'''
#ifdef __SWITCH__
        { void switch_begin_exit_sound(bool); switch_begin_exit_sound(mem.ReadU8(c.SP+0x140u)!=0); }
#endif''').replace('        L80015464: ;','''#ifdef __SWITCH__
        { void switch_loading_text(const Cpu&,Memory&); switch_loading_text(c,m); }
#endif
        L80015464: ;''').replace(again,'''#ifdef __SWITCH__
        { bool switch_exit_sound_done(const Cpu&,Memory&);
          if(switch_exit_sound_done(c,m)){
              c.V0=0x80110000u; PgxpCpu_Invalidate(2);
              goto L8001548C;
          } }
#endif
'''+again).replace('        L8001548C: ;','''        L8001548C: ;
#ifdef __SWITCH__
        { void switch_end_exit_sound(Memory&); switch_end_exit_sound(m); }
#endif''')
            if direct and module=='front' and name=='PSXExitFrontend__Fv':
                for call,stage in [('front_CleanupSpinningCars__Fv','preview'),
                                   ('nfs4_Audio_DeInitDriver__Fv','audio')]:
                    edge='        '+call+'(c, m);'
                    if body.count(edge)!=1:raise ValueError('Front-end shutdown changed')
                    body=body.replace(edge,edge+f'''
#ifdef __SWITCH__
        {{ void switch_transition(const char*); switch_transition("{stage} closed"); }}
#endif''')
            if direct and module=='nfs4':
                body=music_queue(name,body)
                body=presentation_hooks(name,body)
                if name=='TrsProj_TransformProjectVertex__FP10matrixtdefP8coorddefiT1P12Draw_tVertex':
                    # Keep the original stores, flags and scratch coordinates.
                    # Only the four car-shadow vertices need the pre-shift values.
                    edge='        nfs4_transform(c, m);'
                    if body.count(edge)!=1 or body.count('>> 10)')!=3:
                        raise ValueError('Shadow corner transform changed')
                    body=body.replace(edge,edge+'''
        if(c.S5==4u && c.S2-0x80117ba0u<32u)direct::ShadowCorner(c,m);''')
                if name=='LoadShapesAndMakePmx_EnvMap__FPcP12Draw_tPixMapii':
                    edge='        L800BA4D0: ;'
                    if body.count(edge)!=1:raise ValueError('Environment map loader changed')
                    body=('#ifdef __SWITCH__\n        const u32 map_base=c.A1;\n#endif\n'+
                          body.replace(edge,edge+'''
#ifdef __SWITCH__
        { void switch_loaded_maps(u32,u32); switch_loaded_maps(map_base,c.S1); }
#endif'''))
                if name=='iSNDrestore':
                    edge='            goto L801003BC;'
                    if body.count(edge)!=1:raise ValueError('Audio shutdown changed')
                    body=body.replace(edge,'''#ifdef __SWITCH__
            { void switch_audio_yield(); switch_audio_yield(); }
#endif
'''+edge)
                if name=='AudioCmn_PlayFESFXVol__Fii':
                    play='        nfs4_SNDplay(c, m);'
                    if body.count(play)!=1:raise ValueError('Menu voice dispatch changed')
                    body=body.replace(play,play+'''
#ifdef __SWITCH__
        { void switch_fe_voice(u32); switch_fe_voice(c.V0); }
#endif''')
                if name=='func_8009C7C8':
                    body='''#ifdef __SWITCH__
        { void switch_transition(const char*); switch_transition("input setup"); }
#endif
'''+body
                    # Native HID is already connected. Allow two pad samples
                    # before checking the controller type, without waiting
                    # for a legacy controller handshake (100 timer ticks).
                    wait='        nfs4_timedwait(c, m);'
                    if body.count(wait)!=1 or '0x8009C9D4u' not in body:
                        raise ValueError('Controller initialization changed')
                    body=body.replace(wait,'''#ifdef __SWITCH__
        c.A0=5u; PgxpCpu_Invalidate(4);
#endif
'''+wait)
                if name=='RPause_StopPauseMenu__Fv':
                    # The render can cross the next vblank before VSync.
                    # In that case the wait loop never services the input IRQ.
                    sync='        nfs4_VSync_nfs4(c, m);'
                    if body.count(sync)!=1:raise ValueError('Pause presentation changed')
                    body=body.replace(sync,sync+'''
        { void poll_pause_field(Cpu&,Memory&); poll_pause_field(c,m); }''')
                if name in ('MPause_StartPauseMenu__Fv','MPause_EndPauseMenu__Fv'):
                    body='        { void reset_pause_input(); reset_pause_input(); }\n'+body
                if name=='ProcessInput__25tPMenuItemLeftRightSliderR13tInputKeyTypeR13tPMenuCommand':
                    # Both normal and per-player sliders reach this handler.
                    # Replace only the step before the original clamp, write,
                    # audio feedback and command acknowledgement.
                    body='        const u32 sliderLimit=m.ReadU8(c.A0+0x10u);\n'+body
                    for sign,increase in (('-', 'false'),('+', 'true')):
                        step='        { auto _s = c.V1; auto _t = c.V0; c.V1 = _s '+sign+' _t;'
                        if body.count(step)!=1:raise ValueError('Pause slider arithmetic changed')
                        body=body.replace(step,'''        { u32 pause_slider_delta(u32,u32,bool);
          c.V0=pause_slider_delta(c.V1,sliderLimit,'''+increase+'''); PgxpCpu_Invalidate(2); }
'''+step)
                if name=='MPause_Logic__Fv':
                    # The retail menu discards an edge while the cursor slides.
                    # Finish the previous slide on the next decoded command.
                    # Keep the input mapping, debounce and submenu dispatch.
                    edge='        L8009F340: ;'
                    step='        mem.WriteU16((c.GP + 0x1886u), (u16)c.V0);'
                    if body.count(edge)!=1 or body.count(step)!=1:
                        raise ValueError('Pause menu selection changed')
                    body=body.replace(edge,edge+'''
        { u32 pause_direction(u32,bool);
          const u32 key=mem.ReadU32(c.SP+0x18u);
          // S0 holds the selected item's Debounce result (zero for sliders).
          const u32 direction=pause_direction(key,c.S0==0);
          if(direction!=key)mem.WriteU32(c.SP+0x18u,direction); }
        if(mem.ReadU32(c.SP+0x18u) && mem.ReadU16(c.GP+0x1884u)){
            mem.WriteU16(c.GP+0x1884u,0);
            mem.WriteU32(mem.ReadU32(c.GP+0x188cu)+4u,1);
        }''')
                    # Scale by distance, including wraparound, so the highlight
                    # reaches its destination within four draws at 60 Hz.
                    body=body.replace(step,'''        {
            const int delta=int16_t(c.S0);
            int pause_cursor_step(int);
            c.V0=u32(pause_cursor_step(delta));
            PgxpCpu_Invalidate(2);
        }
'''+step)
                if name=='Nfs2_ResetGame__Fv':
                    edge='        nfs4_Sim_Restart__Fv(c, m);'
                    if body.count(edge)!=1:raise ValueError('Race restart dispatch changed')
                    body=body.replace(edge,edge+'''
        { void observe_pause_restart(); observe_pause_restart(); }''')
                if name=='Sim_ProcessPause__Fv':
                    edge='        nfs4_MPause_Logic__Fv(c, m);'
                    if body.count(edge)!=1:raise ValueError('Pause logic dispatch changed')
                    body=body.replace(edge,edge+'''
        { void observe_pause_selection(Memory&,u32,u32);
          observe_pause_selection(m,c.GP,c.V0); }''')
                if name=='Loading_DrawLoadingScreen__Fv':
                    # The second environment selects the populated display
                    # page. It has no VSync before the next blocking read.
                    select='        nfs4_Draw_SetEnvironment__Fiiiiiiii(c, m);'
                    if body.count(select)!=2 or '0x800DBDD4u' not in body:
                        raise ValueError('Loading page selection changed')
                    head,tail=body.rsplit(select,1)
                    body=head+select+'''
#ifdef __SWITCH__
        { void present_loading_screen(u32); present_loading_screen(0); }
#endif
'''+tail
                if name=='Loading_UpdateLoadingScreen__Fi':
                    # This path updates the visible VRAM page directly, without
                    # a swap or VSync. Present once after the entire strip.
                    done='        L800DBE9C: ;'
                    if body.count(done)!=1 or body.count('nfs4_Draw_DrawDirectScreen__FP8shapetblii(c, m);')!=1:
                        raise ValueError('Loading progress loop changed')
                    body=body.replace(done,done+'\n        void present_loading_screen(u32); present_loading_screen(c.S3);')
                if name=='Draw_DirectSetEnvironment__Fiiiiiiiiii':
                    # The PS1 display-mode switch spins for half a second while
                    # the mask is off. The race already uses a fixed native
                    # surface. Keep the timer read and register side effects.
                    wait='        nfs4_timedwait(c, m);'
                    if (body.count(wait)!=1 or '0x800BF2D4u' not in body or
                            body.count('nfs4_SetDispMask_nfs4(c, m);')!=2):
                        raise ValueError('Display mode transition changed')
                    body=body.replace(wait,'''#ifdef __SWITCH__
        // EGL stays at 1280x720 across all display page changes.
        c.A0=0u;PgxpCpu_Invalidate(4);
#else
        if(Display_RaceActive){c.A0=0u;PgxpCpu_Invalidate(4);}
#endif
'''+wait)
                if name=='Sim_MainGameLoop__Fv':
                    # This edge is taken only when the input queue has no tick
                    # ready. Keep the common input/exit handling after the join.
                    idle='        goto L800B7E70;\n        L800B7D8C: ;'
                    if body.count(idle)!=1 or body.count('L800B7A8C: ;\n        Interrupts_Poll(c, m);')!=1:
                        raise ValueError('Simulation idle loop changed')
                    body=body.replace(idle,'#if defined(__vita__) || defined(__SWITCH__)\n'
                        '        void yield_idle_simulation(); yield_idle_simulation();\n'
                        '#endif\n'+idle)
                if name=='AudioTrk_PreLoad__Fv':
                    edge='        nfs4_systemtask(c, m);\n        goto L8007DD84;'
                    if body.count(edge)!=1 or 'L8007DD84: ;\n        Interrupts_Poll(c, m);' not in body:
                        raise ValueError('Audio preload wait loop changed')
                    body=body.replace(edge,'        nfs4_systemtask(c, m);\n'
                                      '        { void poll_preload_data(); poll_preload_data(); }\n'
                                      '        goto L8007DD84;')
                    body=body.replace('        goto L8007DD84;',
                        '        { bool pause_bank_scan(bool);\n'
                        '          if(!c.S3 && pause_bank_scan(true))goto L8007DEA8; }\n'
                        '        goto L8007DD84;')
                    entry='        L8007DD84: ;'
                    body=body.replace(entry,'        { void bank_timeout(u32&); bank_timeout(c.S7); }\n'+entry)
                if name=='func_800775EC':
                    # The first loop also services streaming music. The CD layer
                    # restricts early delivery to shared effects sectors here.
                    init='        nfs4_AudioCmn_Init__Fv(c, m);'
                    poll='        L800776B4: ;\n        Interrupts_Poll(c, m);'
                    done='        L800777EC: ;'
                    if any(body.count(anchor)!=1 for anchor in (init,poll,done)):
                        raise ValueError('Shared effects wait loop changed')
                    body=body.replace(init,init+'\n        { void shared_audio_preload(bool); shared_audio_preload(true); }')
                    body=body.replace(poll,'        L800776B4: ;\n'
                                           '        { void poll_preload_data(); poll_preload_data(); }\n'
                                           '        Interrupts_Poll(c, m);')
                    body=body.replace(done,done+'\n        { void shared_audio_preload(bool); shared_audio_preload(false); }')
                    # Only fast-fill the sound effects banks. Resume timed CD
                    # delivery before the music system enables its stream.
                    refill='        nfs4_AudioTrk_PreLoad__Fv(c, m);'
                    if body.count(refill)!=1 or '0x800777F4u' not in body:
                        raise ValueError('Audio preload call changed')
                    body=body.replace(refill,
                        '        { void race_audio_preload(bool); race_audio_preload(true);\n'+refill+
                        '\n        race_audio_preload(false); }')
                    # GetAsyncSfx rescans the live requests from the start after
                    # every poll. Yield only there, with no outstanding stack
                    # references. Keep the original absolute timeout per bank.
                    start=body.index(init)+len(init)
                    end=body.index('        race_audio_preload(false); }',start)+len('        race_audio_preload(false); }')
                    banks=body[start:end]
                    banks=banks.replace('        L800776B4: ;',
                        '        { void bank_timeout(u32&); bank_timeout(c.S6); }\n'
                        '        L800776B4: ;\n'
                        '        { bool pause_bank_scan(bool);\n'
                        '          if(!c.S1 && pause_bank_scan(false)){\n'
                        '              void shared_audio_preload(bool); shared_audio_preload(false); return; } }')
                    banks=banks.replace('        c.RA = 0x800777F4u;', '        track_bank: ;\n        c.RA = 0x800777F4u;')
                    helper_definition+=('void scan_reset_banks(Cpu& c,Memory& m,bool track){\n'
                        '        auto& mem=m;\n        if(track)goto track_bank;\n'+banks+'\n}\n')
                    body=body[:start]+'\n        { void begin_reset_banks(Cpu&,Memory&); begin_reset_banks(c,m); }'+body[end:]
                    # Check the live buffered count as soon as it is ready.
                    # Preserve the game's minimum fill and timeout checks.
                    boundary='        c.RA = 0x80077844u;'
                    if (body.count(boundary)!=1 or body.count('L8007784C: ;')!=1 or
                            body.count('nfs4_AudioMus_Buffered__Fv(c, m);')!=3 or
                            body.count('nfs4_AudioMus_Threshold__Fv(c, m);')!=4):
                        raise ValueError('Audio buffer wait changed')
                    body=body.replace(boundary,
                        '        c.S2=c.S0; if(Pgxp_CpuTracking) PgxpCpu_Move(18,16,c.S2);\n'+boundary)
                    # The waiting loop only pumps systemtask. During an existing
                    # race it also runs every simulation tick, including results.
                    edge='        nfs4_systemtask(c, m);\n        goto L8007784C;'
                    if body.count(edge)!=1:raise ValueError('Music refill loop changed')
                    body=body.replace(edge,'        nfs4_systemtask(c, m);\n'
                        '        { bool defer_music_refill(Cpu&,Memory&);\n'
                        '          if(defer_music_refill(c,m))goto L800778BC; }\n'
                        '        goto L8007784C;')
                    for address,enter in [('80077830','true'),('800778C4','false')]:
                        edge=f'        c.RA = 0x{address}u;'
                        if body.count(edge)!=1:raise ValueError('Music buffer wait changed')
                        body=body.replace(edge,'        { void measure_music_wait(bool); '
                                          f'measure_music_wait({enter}); }}\n'+edge)
                if name=='systemtask':
                    if body.count('        return;')!=1:raise ValueError('System task exit changed')
                    body=body.replace('        return;','        { void observe_music_refill(Cpu&,Memory&); '
                                      'observe_music_refill(c,m); }\n        return;')
                if name=='Draw_StopFrameRender__Fv':
                    hook='        direct::end_frame();'
                    if body.count(hook)!=1:raise ValueError('Frame completion changed')
                    body=body.replace(hook,hook+'\n        { void resume_reset_banks(Cpu&,Memory&); resume_reset_banks(c,m); }')
                if name=='Nfs2_ResetGame__Fv':
                    body='        void preload_race_track(Memory&); preload_race_track(m);\n'+body
                action={'Cars_InitializeCarTablesFlagsAndCounters__FP8Car_tObj':'Car',
                        'SimQueue_SetCurrentInput__Fi':'Tick',
                        'func_8007ACE4':'Music',
                        'func_800B92D8':'PursuitEnd',
                        'Cars_CleanUp__Fv':'Cleanup',
                        'Physics_RampCarControlValues__FP8Car_tObj':'Controls'}.get(name)
                if name in ('Replay_DoReplay__FP8Car_tObj','Control_Human__FP8Car_tObj'):
                    body='        if(nfs4lan::input(m,c.A0))return;\n'+body
                if name=='Sim_ProcessSimSchedules__Fv':
                    edge='        L800B784C: ;\n'
                    if body.count(edge)!=1:raise ValueError('Traffic half-step boundary changed')
                    body=body.replace(edge,edge+'        nfs4lan::step(nfs4lan::Hook::TrafficHalf,m,m.ReadU32(0x8011f368u));\n')
                if name in ('HighExecute__14AIHigh_Traffic','AIPhysic_Main__FP8Car_tObj'):
                    car='m.ReadU32(c.A0)' if name.startswith('HighExecute') else 'c.A0'
                    body=f'        if(nfs4lan::remoteTraffic({car}))return;\n'+body
                if name in ('func_800644B4','HandleCops__13AIHigh_Player','Newton_CheckForSpikeBelts__FP13BO_tNewtonObj'):
                    body='        if(nfs4lan::remotePursuit())return;\n'+body
                if name=='SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t':
                    body='        nfs4lan::step(nfs4lan::Hook::Blockade,m,c.A1);\n'+body
                if name=='Stats_TrackEndGame__Fv':
                    body="""        if(nfs4lan::pursuitEnded()&&!m.ReadU32(0x8011f380)){
            m.WriteU32(0x8011f380,1);
            Cpu finish=c;finish.A0=2;
            nfs4_func_800B92D8(finish,m);
            return;
        }
"""+body
                if name=='func_80076B90':
                    body="""        {
            u32 args[3];
            if(c.GP==0x8013d83cu && c.SP>=0x80011000u &&
               c.SP<=0x80200000u && !(c.SP&3) && nfs4lan::prepareBlockade(m,args)){
                Cpu scene=c;
                if(!args[0]){
                    nfs4_Object_ClearCustomObjects__Fv(scene,m);
                }else{
                    scene.SP-=0x30;
                    scene.A0=0;
                    scene.A1=scene.SP+0x10;
                    m.WriteU32(scene.A1+8,args[0]);
                    m.WriteU32(scene.A1+0x14,args[1]);
                    m.WriteU32(scene.A1+0x18,args[2]);
                    nfs4_SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t(scene,m);
                }
            }
        }
"""+body
                    body=('        {\n'
                          '            u32 changes[18];\n'
                          '            const auto count=nfs4lan::presentTraffic(m,changes);\n'
                          '            for(unsigned i=0;i<count;++i){\n'
                          '                Cpu palette=c;\n'
                          '                palette.A0=changes[2*i];palette.A1=changes[2*i+1];\n'
                          '                nfs4_R3DCar_ChangeTrafficColor__FP8Car_tObji(palette,m);\n'
                          '            }\n'
                          '        }\n')+body
                if name=='Input_Interface__FUli':
                    body='        if(c.A0==21)nfs4lan::step(nfs4lan::Hook::MusicInput,m,c.A0);\n'+body
                if name=='Cars_InitializeCarTablesFlagsAndCounters__FP8Car_tObj':
                    if body.count('        return;')!=1:raise ValueError('Car table epilogue changed')
                    body=body.replace('        return;', '        nfs4lan::step(nfs4lan::Hook::AfterCar,m);\n        return;')
                if name=='Input_Store__Fv':
                    body='        if(!nfs4lan::admitInput())return;\n'+body
                if name=='Collide_CheckForCollisionBetween__FP13BO_tNewtonObjT0':
                    body='        if(nfs4lan::pair(m,c.A0,c.A1,false)){c.V0=0;return;}\n'+body
                if name=='Collide_DoObjectObjectCollision__FP13BO_tNewtonObjT0P8coorddefT2':
                    body='        nfs4lan::pair(m,c.A0,c.A1,true);\n'+body
                if action:
                    body=f'        nfs4lan::step(nfs4lan::Hook::{action},m,c.A0);\n'+body
                if name=='Physics_RampCarControlValues__FP8Car_tObj':
                    body='        void full_race_driver(Memory&,u32); full_race_driver(m,c.A0);\n'+body
                for owner,hook,after in (
                    ('Nfs2_GameModuleStartUp__FPi','nfs4_func_8009C7C8(c, m);','void configure_full_race(Memory&); configure_full_race(m); nfs4lan::step(nfs4lan::Hook::Setup,m);'),
                    ('Hud_Render__Fv','nfs4_Hud_RenderStatsView__Fv(c, m);','void full_race_stats(); full_race_stats();'),
                    ('Draw_StopFrameRender__Fv','direct::end_frame();','void full_race_frame(Memory&); full_race_frame(m);')):
                    if name==owner:
                        if body.count(hook)!=1:raise ValueError('Race verification hook changed: '+owner)
                        body=body.replace(hook,hook+'\n        '+after)
            if direct and module=='nfs4':
                fast={
                    'SetStrip__FP12BWorldSm_Pos':('select_road_strip','RoadStripReference'),
                    'GetFirstStmQuadPts__FP12BWorldSm_PosP8CCOORD16':('first_road_corners','FirstCornersReference'),
                    'GetStmQuadPts__FP12BWorldSm_PosP8coorddef':('road_world_corners','WorldCornersReference'),
                    'BWorldSm_FindClosestQuadRez__FP8coorddefP12BWorldSm_Posi':('cached_ground_quad','GroundQuadReference'),
                    'Camera_TooSteep__FiP12BWorldSm_Pos':('cached_camera_slope','CameraSlopeReference'),
                    'rdiv':('scalar_ratio','RatioReference'),
                    'R3DCar_MATRIX3DT_Copy__FPiT0':('copy_car_rotation','RotationCopyReference'),
                    'fixedatan':('scalar_atan','AtanReference'),
                    'fixedsincos':('scalar_sincos','SinCosReference'),
                    'BWorld_IsSliceInBuildList__Fi':('slice_visible','SliceReference'),
                    'Draw_CircleClip__FP8coorddefT0i':('circle_visible','CircleReference'),
                    'fixedxformx':('rotation_x','AxisXReference'),
                    'fixedxformy':('rotation_y','AxisYReference'),
                    'fixedxformz':('rotation_z','AxisZReference'),
                    'transform':('transform_vector','VectorFrameReference'),
                    'Math_fasttransmult__FP10matrixtdefN20':('compose_matrices','MatrixFrameReference'),
                    'Flare_QuadFlare__FPli':('draw_quad_flare','QuadFlareReference'),
                }.get(name)
                if fast:
                    native,reference=fast
                    if native=='select_road_strip' and (body.count('Interrupts_Poll(')!=2 or
                            'L8007F988:' not in body or '0x1864u' not in body):
                        raise ValueError('Road strip selection changed')
                    if native=='first_road_corners' and (body.count('mem.WriteU16(')!=8 or
                            body.count('nfs4_SetStrip__FP12BWorldSm_Pos(c, m);')!=1):
                        raise ValueError('Local road corners changed')
                    if native=='road_world_corners' and (body.count('mem.WriteU32(')!=12 or '0x6Cu' not in body):
                        raise ValueError('World road corners changed')
                    if native=='cached_ground_quad' and (body.count('nfs4_fixedmult(c, m);')!=8 or
                                                        'L80080644:' not in body or 'Interrupts_Poll(' in body):
                        raise ValueError('Ground quad tests changed')
                    if native=='cached_camera_slope' and (body.count('nfs4_func_80080F44(c, m);')!=2 or
                                                         body.count('nfs4_fixedmult(c, m);')!=6 or '0xB4FCu' not in body):
                        raise ValueError('Camera slope test changed')
                    if native=='copy_car_rotation' and (body.count('Interrupts_Poll(')!=1 or 'L800B0848:' not in body):
                        raise ValueError('Car rotation copy changed')
                    if native=='scalar_ratio' and (body.count('Interrupts_Poll(')!=3 or 'L800E5034:' not in body):
                        raise ValueError('Fixed division changed')
                    if native=='scalar_atan' and (body.count('nfs4_make64(c, m);')!=1 or
                            body.count('nfs4_divu64(c, m);')!=1 or 'L800EDFB8:' not in body or
                            '0x74A8u' not in body or '0x743Cu' not in body or 'Interrupts_Poll(' in body):
                        raise ValueError('Fixed angle interpolation changed')
                    if native=='scalar_sincos' and (body.count('nfs4_intsincos(c, m);')!=1 or body.count('PgxpCpu_Mult(')!=2):
                        raise ValueError('Fixed sine correction changed')
                    if native=='slice_visible' and (body.count('Interrupts_Poll(')!=1 or 'L8007EAC4:' not in body):
                        raise ValueError('Visible slice list changed')
                    if native=='circle_visible' and ('L800C9DF4:' not in body or 'Interrupts_Poll(' in body):
                        raise ValueError('Circle clip changed')
                    if native.startswith('rotation_') and (body.count('nfs4_fixedsincos(c, m);')!=1 or
                            ('0x%Xu'%(0x800eb528+'xyz'.index(native[-1])*0x64)) not in body):
                        raise ValueError('Axis rotation changed')
                    if native=='compose_matrices' and body.count('Interrupts_Poll(')!=2:
                        raise ValueError('Matrix polling loop changed')
                    if native=='draw_quad_flare' and body.count('nfs4_Flare_Tri__FPlN20i(c, m);')!=4:
                        raise ValueError('Flare triangle fan changed')
                    if native=='scalar_atan' and independent and projected:
                        invoke='        nfs4_divu64(c, m);'
                        tail=body[body.index(invoke)+len(invoke):]
                        if ('c.A1 = c.V0 >> 8;' not in tail.splitlines()[1] or
                                'c.T3' in tail or 'c.A2 = mem.ReadU32(c.V1);' not in tail):
                            raise ValueError('Car angle division outputs changed')
                        halo=body.replace(invoke,'        bool divide_halo_angle(Cpu&);\n'
                                          '        if(!divide_halo_angle(c))nfs4_divu64(c, m);')
                        helper_definition+='void halo_angle(Cpu& c,Memory& m){\n'+halo+'}\n'
                    helper_definition+=f'void {reference}(Cpu& c,Memory& m){{\n'+body+'}\n'
                    body=(f'        bool {native}(Cpu&,Memory&);\n'
                          f'        if(!{native}(c,m)){reference}(c,m);\n')
                    cases=('cached_ground_quad','cached_camera_slope','scalar_ratio','scalar_sincos','copy_car_rotation',
                           'slice_visible','circle_visible','rotation_x','rotation_y','rotation_z')
                    indices={key:i for i,key in enumerate(cases)}
                    indices.update(select_road_strip=26,first_road_corners=27,road_world_corners=28,scalar_atan=29)
                    if native in indices:
                        index=indices[native]
                        body=('#ifdef NFS4_VERIFY_SIMULATION\n'
                              f'        bool {native}(Cpu&,Memory&);\n'
                              '        void check_simulation(Cpu&,Memory&,unsigned,bool(*)(Cpu&,Memory&),GameFunction);\n'
                              f'        check_simulation(c,m,{index},{native},{reference});\n'
                              '#else\n'+body+'#endif\n')
                hot=name.startswith(('Flare_', 'R3DCar_', 'Newton_', 'BWorldSm_', 'RawFindClosest',
                                     'Camera_', 'func_800B', 'DrawC_', 'func_800C47B4',
                                     'Weather_', 'Hrz_', 'DrawW_BuildChunk', 'Physics_', 'Horizon_',
                                     'AIPhysic_', 'Car_', 'Cars_', 'Collide_', 'Sim_', 'Sched_', 'AudioTrk_',
                                     'Draw_kCtrlSkidmark', 'Input_'))
                body=fuse_tagged_access(body,hot)
                if name in ('func_800B2E30','R3DCar_InsertAllListFacet__FP13DRender_tView'):
                    helper_definition=fuse_tagged_access(helper_definition,True)
            if module=='nfs4' and direct and projected:
                if name=='func_800B2E30':
                    oracle,helper_definition=simulation_regions('resident_material',helper_definition)
                    helper_definition=oracle+helper_definition
                extra,body=simulation_regions(name,body,vehicle_jobs,independent,part_transforms)
                helper_definition+=extra
                if vehicle_jobs and name=='func_800ACDF8':
                    after='        nfs4_Physics_RampCarControlValues__FP8Car_tObj(c, m);'
                    prefix,suffix=body.split(after)
                    if '0x800AD1D4u' not in prefix or '0x118u' not in suffix:
                        raise ValueError('Player control boundary changed')
                    helper_definition+=('static void player_reference(Cpu& c,Memory& m){auto& mem=m;\n'
                                        +suffix+'}\n')
                    body=(prefix+after+'\n        void apply_player_forces(Cpu&,Memory&,GameFunction);\n'
                          '        apply_player_forces(c,m,player_reference);\n')
                stage={
                    'Sim_ProcessSimSchedules__Fv':'Scheduler',
                    'Physics_SimCar__FP8Car_tObj':'Physics',
                    'Camera_GetViewInfo__FiP17DRender_tCalcViewi':'Camera',
                    'Draw_kCtrlSkidmark__FP18Draw_tCtrlSkidmark':'Skidmarks',
                    'func_800B0868':'Pose',
                }.get(name)
                if stage:
                    body=('#ifdef __vita__\n'
                          f'    simulation_profile::Scope stage_timer(simulation_profile::{stage});\n'
                          '#endif\n'+body)
            if direct and projected and independent:
                if (module,name)==('nfs4','blockmove'):
                    label='        L800E6EEC: ;'
                    if body.count(label)!=1 or body.count('goto L800E6EEC;')!=1:
                        raise ValueError('Forward block copy loop changed')
                    body=body.replace(label,label+'\n        if(c.A2>=128){void copy_menu_blocks(Cpu&,Memory&);copy_menu_blocks(c,m);}')
                if (module,name)==('nfs4','unrefpack'):
                    label='        L800F5C9C: ;'
                    if body.count(label)!=1:
                        raise ValueError('Menu unpack loop changed')
                    body=body.replace(label,'        { void decode_menu_resource(Cpu&,Memory&); decode_menu_resource(c,m); }\n'+label)
            if direct and projected:
                # The same synchronous waits as apply_patches.py. Switch runs
                # these on the game thread, without the Vita simulation loop.
                waits={('nfs4','FILE_waitop'):'800ECB9C',
                       ('nfs4','STREAM_destroy'):'800FDB34',
                       ('front','Initialize__7tScreen'):'8002612C',
                       ('front','func_8003895C'):'80038AEC',
                       ('front','Initialize__17tScreenTrophyRoom'):'80040D10',
                       ('front','VIDEO_create__Fiiiii'):'80051218'}
                if not independent:
                    waits[('front','CleanupSpinningCars__Fv')]='8004DF78'
                label=waits.get((module,name))
                if label:
                    edge='        L'+label+': ;\n        '
                    original=edge+'Interrupts_Poll(c, m);'
                    if body.count(original)!=1:
                        raise ValueError('Menu wait loop changed: '+name)
                    fallback=('{ void menu_load_poll(Cpu&,Memory&); menu_load_poll(c,m); }'
                              if independent else 'Interrupts_Poll(c, m);')
                    body=('#ifdef __SWITCH__\n'
                          '        void switch_menu_load_poll(Cpu&,Memory&,u32,u32&);\n'
                          '        u32 wait_report=0;\n'
                          '#endif\n'+body.replace(original,edge+'#ifdef __SWITCH__\n'
                          f'        switch_menu_load_poll(c,m,0x{label}u,wait_report);\n'
                          '#else\n        '+fallback+'\n#endif'))
            if direct and projected and module=='nfs4':
                if hot or name.startswith(('Sfx_', 'DrawObject', 'ObjectClipped', 'Math_', 'fixedatan', 'intatan', 'func_800C')):
                    body=group_register_spans(body)
                    if name in ('func_800B2E30','R3DCar_InsertAllListFacet__FP13DRender_tView'):
                        helper_definition=group_register_spans(helper_definition)
                # A non-expiring poll only decrements a scalar. Keep real
                # service, including nested polls, at the original call site.
                body=body.replace('Interrupts_Poll(', 'simulation_poll(')
                helper_definition=helper_definition.replace('Interrupts_Poll(', 'simulation_poll(')
            name = module+'_'+name
            names.add(name)
            sig = f'void {name}(Cpu& c, Memory& m)'
            declarations.append(sig+';')
            profile_id=len(profile_names)
            profile_names.append(name)
            functions.append(helper_definition+sig+' {\n#ifdef NFS4_PROFILE_FUNCTIONS\n    GameScope sample('+str(profile_id)+');\n#endif\n'+body+'\n}\n')
        entries = sorted((int(a,16),mod+'_'+name) for a,mod,name in ADDRESS.findall(source))
        missing = {name for _,name in entries}-names
        if missing or not entries or len(set(a for a,_ in entries))!=len(entries):
            raise ValueError(f'{module}: invalid dispatch table, missing {missing}')
        tables.append(entries)
        for i in range(0,len(functions),36):
            path=output/f'{module}_{i//36:03}.cpp'
            profile_header=('#include "simulation_profile.hpp"\n' if any('simulation_profile::Scope' in f for f in functions[i:i+36]) else '')
            if direct and projected:
                if any('projected_cpu::register_span<' in f for f in functions[i:i+36]):
                    profile_header+='#include "register_span.hpp"\n'
                profile_header+='#ifdef NFS4_VERIFY_SIMULATION\n#include "platform.hpp"\n#endif\n'
            if any('nfs4lan::' in f for f in functions[i:i+36]):profile_header+='#include "lan.hpp"\n'
            if any('DrivingControls::capture(' in f for f in functions[i:i+36]):profile_header+='#include "driving_controls.hpp"\n'
            if any('apply_start_camera(' in f for f in functions[i:i+36]):profile_header+='#include "race_camera.hpp"\n'
            write(path,'#include "game.hpp"\n'+profile_header+'#include <algorithm>\n#ifdef NFS4_PROJECTED_PRECISION\n#include "projection.hpp"\n#include "projected_cpu.hpp"\n#include "draw_packet.hpp"\n#endif\n#ifdef NFS4_PROFILE_FUNCTIONS\n#include "phase.hpp"\n#endif\nnamespace nfs4vita {\n'+
                  '\n'.join(functions[i:i+36])+'}\n')
            units.append(path)

    if projected:
        write(output/'car_visibility.inc',standalone_visibility(visibility_functions))
        declarations.extend(('void begin_car_visibility(Memory&,u32);',
                             'void store_ground_projection(unsigned,u32,u32);',
                             'bool consume_car_visibility(Cpu&,Memory&);',
                             'void end_car_visibility();',
                             'namespace geometry { void prefetch_road_group(Memory&,u32,bool); }'))
    if len(profile_names)>4096:raise ValueError('Vita frame profiler function table is too small')
    write(output/'profile-names.txt','\n'.join(profile_names)+'\n')
    calls.pop('Dispatcher',None)
    special={'Bios':ROOT/'generated/Stubs.cs'}
    files=list(RUNTIME.rglob('*.cs'))+list((ROOT/'patches').rglob('*.cs'))
    properties={'Pgxp_CpuTracking','Pgxp_Enabled','Display_RaceActive','Display_MenuModelFrame','HighStakesSettings_UnlockAll'}
    for cls, names in sorted(calls.items()):
        names={name for name in names if cls+'_'+name not in properties}
        if not names:continue
        candidates=[special[cls]] if cls in special else [p for p in files if p.stem==cls]
        if not candidates:
            candidates=[p for p in files if re.search(r'\bclass '+cls+r'\b',p.read_text(encoding='utf-8-sig'))]
        for name in sorted(names):
            found=set()
            for p in candidates:
                s=p.read_text(encoding='utf-8-sig')
                for ret,args in re.findall(r'\bstatic\s+(\w+)\s+'+name+r'\(([^)]*)\)',s):
                    args = re.sub(r'\bbool signed\b','bool is_signed',args)
                    found.add(cpp_types(f'{ret} {cls}_{name}({args});'))
            if not found: raise ValueError(f'No native signature for {cls}.{name}')
            declarations.extend(sorted(found))
    if direct and projected:
        declarations.append('''extern unsigned poll_countdown;
inline void simulation_poll(Cpu& c,Memory& m){
    if(__builtin_expect(poll_countdown==1,0))Interrupts_Poll(c,m);
    else --poll_countdown;
}''')
    wide_macro='#define NFS4_WIDE_MESH_PROJECTION 1\n' if wide_mesh_projection else ''
    direct_header='#define NFS4_DIRECT_DRAWS 1\n#include "direct_draw.hpp"\n' if direct else ''
    if vehicle_jobs:direct_header+='#define NFS4_VEHICLE_JOBS 1\n'
    write(output/'game.hpp','#pragma once\n#include "runtime.hpp"\n'+direct_header+wide_macro+'namespace nfs4vita {\n'+
          '\n'.join(declarations)+'\n}\n')
    data = ['#include "game.hpp"','namespace nfs4vita {']
    for module,entries in zip(MODULES,tables):
        data.append(f'static const Entry {module}_entries[] = {{')
        data.extend(f'    {{0x{address:08x}u, {name}}},' for address,name in entries)
        data.append('};')
    data.append('const FunctionTable game_tables[3] = {')
    data.extend(f'    {{{module}_entries, {len(entries)}}},' for module,entries in zip(MODULES,tables))
    data.extend(['};','}'])
    path=output/'tables.cpp'
    write(path,'\n'.join(data)+'\n')
    if vehicle_jobs:
        from vehicle_step import generate
        step=output/'vehicle_kernel.cpp'
        write(step,generate(vehicle_sources,tables[MODULES.index('nfs4')]))
        units.append(step)
    elif (output/'vehicle_kernel.cpp').is_file():
        # Avoid stale generated code when changing options in place.
        write(output/'vehicle_kernel.cpp','// Vehicle jobs disabled.\n')
    return units+[path]

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output',type=Path)
    print(len(translate(parser.parse_args().output)), 'C++ translation units')
