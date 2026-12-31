"""Share the game's native draw sites with the GXM and GLES validation backends."""
import re

GUARD = re.compile(r'^#if NFS4_DESKTOP_RENDERER\n(.*?)(?:^#else\n(.*?))?^#endif\n', re.M|re.S)

def direct_source(root, module, source):
    def select(match):
        branch, original = match.groups()
        # The CarLight wrapper only assigns desktop interpolation keys. On
        # GXM each frame already owns its car draws, including the native
        # shaped halo fast path. Keep that call at both emission sites.
        if 'Nfs4Port.NativeEffects.CarLight(' in branch:
            if not original or 'Flare_CarShapedHalo__' not in original:
                raise ValueError('Missing the GXM car light call')
            return original
        # The resident scene handles visibility, geometry and object transforms.
        if 'Nfs4Port.Lan.Menu(' in branch:
            return branch.replace('Nfs4Port.Lan.Menu(', 'nfs4lan::menu(')
        if 'DesktopRace.TrackPath(' in branch:
            return branch.replace('Nfs4Port.DesktopRace.TrackPath(m, c.A0);',
                                  'void select_track_file(Memory&,u32); select_track_file(m,c.A0);')
        # The desktop controller art and captions replace individual parts
        # of the guide. Keep the complete original diagram on both handhelds.
        if any(tag in branch for tag in ('ButtonPrompts.', 'NativeDrawBuilders.Controller',
                                         'GlCore.ModernInterface')):
            return original or ''
        # Vita already handles the wheel liners in race_scene_render.hpp
        # and pause input in translate.py, including the slider limit.
        if any(tag in branch for tag in ('NativePreview.RecessLiner', 'DesktopPause.', 'RaceCamera.',
                                         'HighStakesSettings.StepDrivingPreset', 'RaceControls.', 'driveSlot', 'drive.Pedals(',
                                         'UiRules.PauseStep(', 'uint sliderLimit =')):
            return original or ''
        # Desktop audio scheduling and typed vehicle hooks have separate
        # implementations in the Vita runtime. Keep the original game edges.
        if any(tag in branch for tag in ('StreamAudio.', 'ResultsAudio.', 'DesktopVehicles.', 'Nfs4Port.Lan.',
                                         'DesktopAdvanceDone:', 'DesktopResolveLocalDone:',
                                         'MenuResource.Decode(', 'Interrupts.PollMenuLoad(', 'Interrupts.IdleUntilTick(')) or ('DesktopRace.' in branch and 'CapturingCarEffects' not in branch):
            return original or ''
        return branch
    source = GUARD.sub(select, source)
    if '#if NFS4_DESKTOP_RENDERER' in source:
        raise ValueError('Unrecognised native draw guard')
    if module == 'front':
        # PSXFront_AllocateDrawMemory replaces both buffer pointers, while
        # Draw_StartFrameRender uses the last race's GP-relative byte count.
        # At the view setup call A1 still holds the frontend allocation size.
        setup = '        nfs4_nfs4.func_800BEBC0(c, m);'
        if source.count(setup) != 1:
            raise ValueError('Expected one frontend draw memory setup')
        source = source.replace(setup, '        mem.WriteU32((c.GP + 0x1270u), c.A1);\n' + setup)
        for name in ('DesktopMenuShapes', 'DesktopMenuTv'):
            helper = (root/'generated'/(name+'.cs')).read_text(encoding='utf-8')
            # The extra ShapeInfo pointer is only used for desktop help icons.
            helper = helper.replace('NativeDrawBuilders.MenuShape(m, vertices, material, c.S4)',
                                    'NativeDrawBuilders.MenuShape(m, vertices, material)')
            source += re.sub(r'(?:public|private) static void (Desktop\w+)\(',
                             r'public static void \1_Orig(',helper)
        source = re.sub(r'(Desktop(?:DrawShape|ScaleShape|DrawTV))\(c, m\)',r'nfs4_front.\1(c, m)',source)
        source = source.replace('Span<HleVertex> vertices = stackalloc HleVertex[4];','Vertex vertices[4]{};')
        source = source.replace('vertices.Clear();','std::fill_n(vertices,4,Vertex{});')
        source = re.sub(r'(?:var )?material = new PrimFlags \{ Textured = true, Gouraud = \w+(?:, SemiTrans = (\w+))? \};',
                        lambda m:('direct::Material ' if m[0].startswith('var ') else '')+
                        'material = direct::Material('+ (m[1] or 'false')+');',source)
        source = source.replace('PrimFlags material;', 'direct::Material material;')
        source = re.sub(r'(vertices\[\d\]\.)([XYUV])\b',lambda m:m[1]+m[2].lower(),source)
        source = source.replace('ref vertices[','vertices[')
        source = source.replace('new Nfs4Port.NativeDrawBuilders.SliderTile(', 'direct::SliderTile(')
        source = source.replace('Nfs4Port.NativeDrawBuilders.SliderTile tile = default;', 'direct::SliderTile tile{};')
    # The managed diagnostic counter has no C++ runtime symbol. Keep the
    # native order-table watch below, including its write detection.
    source = source.replace('        RecompOne.Runtime.Sdk.LibGpu.CountLegacyClear();\n', '')
    source = source.replace('mem.DrawAudit?.WatchArena(', 'direct::watch_arena(')
    source = re.sub(r'(?:mem|\(\(PSMemory\)m\))\.DrawAudit\?\.WatchOrder\(', 'direct::watch_order(', source)
    source = source.replace('mem.DrawAudit?.EndFrame();', 'direct::end_frame();')
    source = re.sub(r'^\s*(?:mem|\(\(PSMemory\)m\))\.DrawAudit\?.*?;\n','\n',source,flags=re.M)
    source = source.replace('RecompOne.Runtime.Hle.HleVertex skidStart = default;','Vertex skidStart{};')
    source = source.replace('Nfs4Port.NativeDrawBuilders.Active','true')
    source = source.replace('Nfs4Port.NativePreview.Capturing || Nfs4Port.DesktopRace.CapturingCarEffects','true')
    source = source.replace('Nfs4Port.RaceHud.SetNativeAnchor','direct::SetNativeAnchor')
    source = re.sub(r'RecompOne\.Runtime\.Sdk\.LibGpu\.(\w*Native\w+)', r'direct::\1', source)
    source = re.sub(r'Nfs4Port\.Native(?:DrawBuilders|HudElements|HudViews|Effects|Preview|Sky)\.', 'direct::',source)
    source = re.sub(r'\b(?:shaded|transparent|clock|restore|dither): ', '',source)
    return source
