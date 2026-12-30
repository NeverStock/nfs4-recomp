"""Insert LAN calls after the desktop simulation generator has chosen its fast paths."""
def race_tables(src):
    """Apply before generating both the fast and original simulation paths."""
    def after(name, pattern, code, copies=1):
        nonlocal src
        start = src.index(f"    public static void {name}_Orig(")
        end = src.index("\n    }", start)
        body = src[start:end].replace("\n"+code, "")
        if body.count(pattern) != copies:
            raise ValueError("LAN race site changed: "+name)
        lines = body.splitlines()
        body = "\n".join(line+("\n"+code if pattern in line else "") for line in lines)
        src = src[:start]+body+src[end:]

    # Stats_ClearPosition initializes six 16-byte entries. In pursuit there
    # can be more cars than places. Slot 7 aliases TextSys's filename table
    # at 8011f3f8. Limit these local loops, never remove mission target cars.
    for name, reg, n in (
        ("Stats_DoPlayerGlue__Fv", "V0", 2),
        ("Stats_GetPosition__FP8Car_tObj", "V0", 1),
        ("Stats_GetNumOpponents__Fv", "V0", 1),
        ("Stats_TrackStats__FP8Car_tObj", "A1", 1),
    ):
        after(name, f"c.{reg} = mem.ReadU32((c.{reg} - 0x2514u));",
              f"        if (c.{reg} > 6u) c.{reg} = 6u;", n)

    # One local view with multiple human officers is the LAN grid. Vanilla
    # cop 0 is local on every machine. Cop 1, 2 and 3 otherwise overlap.
    # Keep register-relative operands for the desktop layout generator.
    # GP is 8013d83c. V0 is overwritten immediately by the native prologue.
    lan = ("mem.ReadU32((c.GP - 0x28FD0u)) == 1u && mem.ReadU32((c.GP + 0x2B8u)) > 1u"
           " && mem.ReadU32((c.GP - 0x291ECu)) == 10u")
    cop = "NewStage__19AIHigh_BTC_HumanCopiii"
    after(cop, "var mem = (PSMemory)m;", """        if ("""+lan+""")
        {
            uint sections = mem.ReadU32((c.GP + 0x280u));
            c.V0 = mem.ReadU32(c.A0);
            c.V0 = mem.ReadU32((c.V0 + 0x288u));
            uint seat = mem.ReadU32((c.V0 + 0x54u));
            uint stage = mem.ReadU32((c.A0 + 0x64u)) + 1u;
            if (sections > 24u && sections < 65536u && seat >= 1u && seat <= 4u && stage < 10u)
            {
                if (seat == mem.ReadU32((c.GP + 0x2B8u))) seat = 0u;
                c.A2 = mem.ReadU32((c.GP - 0x29368u)) == 0u ? 1u : 0xffffffffu;
                c.A1 = (sections + sections * stage / 10u + (c.A2 == 1u ? sections - 3u * seat : 3u * seat)) % sections;
                c.A3 = 1u;
            }
        }""")
    after(cop, "c.V0 = mem.ReadU32((c.V1 + 0x1B4u));",
          "        if ("+lan+") c.V0 = mem.ReadU32((c.S2 + 0x64u));")
    # Start a moving suspect on the same approach on every machine even
    # when their menu random-number streams advanced a different amount.
    after("NewStage__17AIHigh_BTC_AIPerpP19AIHigh_BTC_HumanCop",
          "c.V0 = (int)c.V0 < 333 ? 1u : 0u;",
          "        if ("+lan+") c.V0 = 0u;")
    return src


def apply(src, *, remove=False):
    hooks = {
        "InGame_SetRamp__Fv": "Ramp",
        "Control_Human__FP8Car_tObj": "Input",
        "Hud_BTC_QuitOut__Fv": "EndBusted",
        "Hud_BustedOverlayOn__FiPcbs": "Busted",
        "Hud_Perp_OverlayOn__Fii": "Perp",
        "Hud_Perp_OverlayOff__Fi": "Perp",
        "Collide_CheckForCollisionBetween__FP13BO_tNewtonObjT0": "Pair",
        "Collide_DoObjectObjectCollision__FP13BO_tNewtonObjT0P8coorddefT2": "Impact",
        "Input_Store__Fv": "AdmitInput",
        "HighExecute__14AIHigh_Traffic": "TrafficAI",
        "func_800644B4": "Pursuit",
        "SetupBlockadeElements__15AIHigh_BasicCopP10blockade_t": "Blockade",
        "func_800B92D8": "PursuitEnd",
        "Stats_TrackEndGame__Fv": "FinishPursuit",
        "HandleCops__13AIHigh_Player": "Pursuit",
        "Newton_CheckForSpikeBelts__FP13BO_tNewtonObj": "Pursuit",
        "AIPhysic_Main__FP8Car_tObj": "TrafficPhysics",
        "func_80076B90": "PresentTraffic",
        "Draw_StopFrameRender__Fv": "Menu",
        "Cars_InitializeCarTablesFlagsAndCounters__FP8Car_tObj": "Car",
        "SimQueue_SetCurrentInput__Fi": "Tick",
        "Sim_ProcessSimSchedules__Fv": "TrafficHalf",
        "Physics_RampCarControlValues__FP8Car_tObj": "Controls",
        "Replay_DoReplay__FP8Car_tObj": "Input",
        "Cars_CleanUp__Fv": "Cleanup",
        "func_8007ACE4": "Music",
        "Input_Interface__FUli": "MusicInput",
        "Nfs2_GameModuleStartUp__FPi": "Setup",
    }
    for name, action in hooks.items():
        head = f"    public static void {name}_Orig(CpuContext c, IMemory m)\n    {{\n"
        if src.count(head) != 1:
            raise ValueError(f"LAN function changed: {name}")
        start = src.index(head) + len(head)
        if action == "Setup":
            call = "        nfs4_nfs4.func_8009C7C8(c, m);\n"
            start = src.index(call, start, src.index("\n    }", start)) + len(call)
        hook = ("#if NFS4_DESKTOP_RENDERER\n"
                f"        Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.{action}, m, c.A0);\n"
                "#endif\n")
        if action == "Ramp":
            # InGame_SetRamp iterates over humans but its controller index
            # array (0x8013eda0) only has room for the local pads.
            edge = "        L800DD9A4: ;\n"
            start = src.index(edge, start, src.index("\n    }", start)) + len(edge)
            hook = "        if (c.S3 >= m.ReadU32(0x8011486cu)) goto L800DDAAC;\n"
        if action in ("Pair", "Impact"):
            expr = "Nfs4Port.Lan.Pair(m, c.A0, c.A1, " + ("true" if action == "Impact" else "false") + ")"
            statement = expr + ";" if action == "Impact" else "if (" + expr + ") { c.V0 = 0; return; }"
            hook = "#if NFS4_DESKTOP_RENDERER\n        " + statement + "\n#endif\n"
        if action in ("Busted", "EndBusted", "Perp"):
            # Both split-screen HUD tables have exactly two elements and
            # ten mission rows each. A failed mission writes both views.
            full = "m.ReadU16(0x8013ec74u) >= 10u || m.ReadU16(0x8013ec76u) >= 10u"
            guard = {
                "Perp": "c.A0 >= 2u",
                "EndBusted": full,
                "Busted": "(c.A3 & 0xffffu) >= 2u || m.ReadU16(0x8013ec74u + (c.A3 & 1u) * 2u) >= 10u"
                           f" || (c.A2 == 0u && ({full}))",
            }
            hook = f"#if NFS4_DESKTOP_RENDERER\n        if ({guard[action]}) return;\n#endif\n"
        if action in ("TrafficAI", "TrafficPhysics"):
            car = "m.ReadU32(c.A0)" if action == "TrafficAI" else "c.A0"
            hook = f"#if NFS4_DESKTOP_RENDERER\n        if (Nfs4Port.Lan.RemoteTraffic({car})) return;\n#endif\n"
        if action == "Blockade":
            hook = hook.replace("m, c.A0", "m, c.A1")
        if action == "TrafficHalf":
            # The game can render after either of the two physics steps.
            # This label is just before the simulation counter increments.
            edge = "        L800B784C: ;\n"
            start = src.index(edge, start, src.index("\n    }", start)) + len(edge)
            hook = hook.replace("m, c.A0", "m, m.ReadU32(0x8011f368u)")
        if action == "FinishPursuit":
            hook = "#if NFS4_DESKTOP_RENDERER\n        if (Nfs4Port.Lan.FinishPursuit(c, m)) return;\n#endif\n"
        if action == "Pursuit":
            hook = "#if NFS4_DESKTOP_RENDERER\n        if (Nfs4Port.Lan.RemotePursuit()) return;\n#endif\n"
        if action == "PresentTraffic":
            hook = "#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.Lan.PresentTraffic(c, m);\n#endif\n"
        if action == "AdmitInput":
            hook = ("#if NFS4_DESKTOP_RENDERER\n"
                    "        if (!Nfs4Port.Lan.AdmitInput()) return;\n"
                    "#endif\n")
        if action == "Input":
            old = hook
            hook = "#if NFS4_DESKTOP_RENDERER\n        if (Nfs4Port.Lan.Input(m, c.A0)) return;\n#endif\n"
            if remove and src.startswith(old, start):
                src = src[:start] + src[start + len(old):]
        if action == "MusicInput":
            hook = hook.replace("        Nfs4Port.", "        if (c.A0 == 21u) Nfs4Port.")
        if action == "Car":
            # Wrap the public trampoline, so both the generated simulation
            # and original code restore the temporary P3/P4 name buffers.
            call = f"        else {name}_Orig(c, m);\n"
            after = "#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.Lan.Step(Nfs4Port.Lan.Hook.AfterCar, m, 0u);\n#endif\n"
            if src.count(call)!=1:
                raise ValueError("LAN car trampoline changed")
            src = src.replace(call+after, call)
            if not remove:
                src = src.replace(call, call+after)
            start = src.index(head) + len(head)
        if remove:
            if src.startswith(hook, start):
                src = src[:start] + src[start + len(hook):]
        elif not src.startswith(hook, start):
            src = src[:start] + hook + src[start:]
    # Both high-level BIOS implementations return no C0 vector table.
    # _patch_gte must still leave the critical section, but reading slot 6
    # at address 0x18 would interpret scratch data as a handler pointer.
    start = src.index("    public static void _patch_gte_Orig(")
    site = "        Dispatcher.Call(c, m, c.T2);\n"
    pos = src.index(site, start, src.index("        L80106E88: ;", start)) + len(site)
    guard = "        if (c.V0 == 0u) goto L80106E88;\n"
    if remove and src.startswith(guard, pos):
        src = src[:pos]+src[pos+len(guard):]
    elif not remove and not src.startswith(guard, pos):
        src = src[:pos]+guard+src[pos:]
    # Statistics has space for two 150-pixel columns. Keep the local
    # column visible and cycle through the remote cars in the other one.
    # RaceSummary and the finishing-order calculation retain the full grid.
    start = src.index("    public static void RaceStatistics__Fv_Orig(")
    end = src.index("\n    }", start)
    body = src[start:end]
    for anchor, statement in (
        ("        c.V1 = mem.ReadU32((c.V1 - 0x250Cu));", "        if (c.V1 > 2u) c.V1 = 2u;"),
        ("        c.V0 = mem.ReadU32((c.V0 - 0x250Cu));", "        if (c.V0 > 2u) c.V0 = 2u;"),
        ("        { var _v = c.V0; c.V0 = c.V0 + 0xCC4u;", """        if (c.S0 == 1u && m.ReadU32(0x8013daf4u) > 2u)
        {
            c.S7 = 1u + (m.ReadU32(c.GP + 0x1440u) / 120u) % (m.ReadU32(0x8013daf4u) - 1u);
            c.S0 = c.S7;
        }"""),
    ):
        pos = body.index(anchor, body.index("L800DADBC: ;") if "c.V0 =" in anchor else 0)
        pos = body.index("\n", pos)+1
        insertion = statement+"\n"
        if remove and body.startswith(insertion, pos):
            body = body[:pos]+body[pos+len(insertion):]
        elif not remove and not body.startswith(insertion, pos):
            body = body[:pos]+insertion+body[pos:]
    src = src[:start]+body+src[end:]
    # Page the single-view Be The Cop results only. In-race overlays and
    # both local split-screen records keep their normal controller indices.
    call = "        nfs4_nfs4.Hud_BTCStats__Fsb(c, m);\n"
    start = src.index("        L800DBC7C: ;")
    end = src.index("        goto L800DBC94;", start)
    body = src[start:end]
    page = ("#if NFS4_DESKTOP_RENDERER\n"
            "        if (c.A0 == 0u) Nfs4Port.Lan.Menu(m, m.ReadU32(c.GP + 0x143Cu), 0u, 0u, 0x113u);\n"
            "#endif\n" + call +
            "#if NFS4_DESKTOP_RENDERER\n"
            "        Nfs4Port.Lan.Menu(m, 0u, 0u, 0u, 0x114u);\n"
            "#endif\n")
    if body.count(call) != 1:
        raise ValueError("LAN mission stats site changed")
    body = body.replace(page, call)
    return src[:start] + (body if remove else body.replace(call, page)) + src[end:]


def apply_front(src):
    # Keep the original FE text, clip, bevel and shadow implementations.
    # Only the synthetic labels use the caller's temporary string instead
    # of a word in the game's language table. See FrontMenu in vita/lan.cpp.
    def insert(name, anchor, replacement, count=1):
        nonlocal src
        start = src.index('    public static void ' + name + '_Orig(')
        end = src.index('\n    }', start)
        body = src[start:end]
        if body.count(anchor) != count:
            raise ValueError('Unexpected LAN menu site in ' + name)
        src = src[:start] + body.replace(anchor, replacement) + src[end:]

    # Use the stock Game Options > Display screen. Its eight slots have
    # different word IDs and per-item fades. Resolve their real coordinates
    # before rendering our label/value with the original arrows and flare.
    if 'Nfs4Port.Lan.Menu(m, c.S0, 0u, 0u, 0x100u)' not in src:
        anchor = '        L8001CDC8: ;'
        insert('Draw__12tOptionsMenu', anchor, anchor + '''
#if NFS4_DESKTOP_RENDERER
        {
            uint rows = Nfs4Port.Lan.Menu(m, c.S0, 0u, 0u, 0x100u);
            if (rows != 0u)
            {
                c.SP -= 0x70u;
                for (uint row = 0u; row < rows; ++row)
                {
                    uint word = Nfs4Port.Lan.Menu(m, c.S0, 0u, c.SP, 0x100u + row);
                    if (word == 0u) continue;
                    c.A0 = word;
                    nfs4_nfs4.func_800B9F58(c, m);
                    uint x = c.V0;
                    c.A0 = word;
                    nfs4_nfs4.func_800B9F78(c, m);
                    uint y = c.V0;
                    c.A0 = c.SP + 0x20u;
                    c.A1 = x;
                    c.A2 = y;
                    nfs4_front.MyLeftRightDraw__22tMenuItemLeftRightFadeii(c, m);
                    c.A0 = 6u;
                    c.A1 = mem.ReadU32(c.SP + 0x28u);
                    c.A2 = mem.ReadU32(c.SP + 0x40u);
                    nfs4_front.CalcTextFadeSelToHi__F13tMenuTextTypess(c, m);
                    c.A0 = c.SP + 0x60u;
                    c.A1 = x + 0x73u;
                    c.A2 = y;
                    c.A3 = c.V0;
                    mem.WriteU32(c.SP + 0x10u, 0u);
                    mem.WriteU32(c.SP + 0x14u, 2u);
                    nfs4_front.FETextRender_FullTextRGB__FPcssics(c, m);
                }
                c.SP += 0x70u;
                goto L8001CE54;
            }
        }
#else
#endif''')
        word = '        nfs4_nfs4.TextSys_Word__Fi(c, m);'
        insert('MyLeftRightDraw__22tMenuItemLeftRightFadeii', word, '''#if NFS4_DESKTOP_RENDERER
        if (c.A0 == c.SP + 0x48u + 0x50u) c.V0 = c.A0;
        else
#else
#endif
''' + word)
        anchor = '        nfs4_front.ProcessInput__5tMenu7tPlayerR13tInputKeyTypeR12tMenuCommand(c, m);'
        insert('ProcessInput__12tOptionsMenu7tPlayerR13tInputKeyTypeR12tMenuCommand', anchor, '''#if NFS4_DESKTOP_RENDERER
        {
            uint sound = Nfs4Port.Lan.Menu(m, c.S0, c.S1, 0u, 0x100u);
            if (sound > 1u)
            {
                c.A0 = sound;
                nfs4_nfs4.AudioCmn_PlayFESFX__Fi(c, m);
            }
            else if (sound == 0u)
                nfs4_front.ProcessInput__5tMenu7tPlayerR13tInputKeyTypeR12tMenuCommand(c, m);
        }
#else
''' + anchor + '''
#endif''')
    if 'Nfs4Port.Lan.Menu(m, c.S2, c.V0, c.S7, 0x110u)' not in src:
        # Hold the validated Start Race command in the FE until the
        # roster is ready. Back still works, including without a keyboard.
        main = 'MainLoop__14tFEApplicationP5tMenu'
        anchor = '        nfs4_front.FEInput_GetKeyFromPlayer__F7tPlayerl(c, m);'
        insert(main, anchor, anchor + '''
#if NFS4_DESKTOP_RENDERER
        if (c.S0 == 0u && Nfs4Port.Lan.Menu(m, c.S2, c.V0, c.S7, 0x110u) != 0u) c.V0 = 0u;
#else
#endif''')
        anchor = '        L80014D20: ;'
        insert(main, anchor, anchor + '''
#if NFS4_DESKTOP_RENDERER
        if (c.S6 == 0u) Nfs4Port.Lan.Menu(m, c.S2, 0u, c.S7, 0x111u);
#else
#endif''')

    if 'Nfs4Port.Lan.Menu(m, 0u, 0u, 0u, 0x112u)' not in src:
        anchor = '        nfs4_front.Front_InitPlayerCars__FR9tFEStream(c, m);'
        insert('Front_BuildStream__FPi', anchor, anchor + '''
#if NFS4_DESKTOP_RENDERER
        Nfs4Port.Lan.Menu(m, 0u, 0u, 0u, 0x112u);
#else
#endif''')

    def direct_menu():
        if 'uint lanCommand = c.A3;' in src:
            return
        anchor = '            if (sound > 1u)'
        insert('ProcessInput__9tMenuNFS47tPlayerR13tInputKeyTypeR12tMenuCommand', anchor, '''
            if (sound == 0x4C414Eu || sound == 0x4C414Fu)
            {
                uint lanCommand = c.A3;
                uint lanTypes = mem.ReadU32(mem.ReadU32(c.A0 + 0x10u) + 0x14u);
                c.A0 = lanCommand;
                nfs4_front.MenuExtended_SetOnePlayer__FR12tMenuCommand(c, m);
                c.A0 = lanCommand;
                nfs4_front.MenuExtended_SetTestDrive__FR12tMenuCommand(c, m);
                if (sound == 0x4C414Eu)
                {
                    c.A0 = lanCommand;
                    nfs4_front.MenuExtended_GoToCarSelect__FR12tMenuCommand(c, m);
                }
                else
                {
                    mem.WriteU32(lanCommand, 1u);
                    mem.WriteU32(lanCommand + 4u, mem.ReadU32(mem.ReadU32(lanTypes + 0x10u) + 0x14u));
                }
            }
            else if (sound > 1u)''')

    # While LAN GAME owns focus, keep the four real buttons alive. Their
    # original draw advances +0x24, measures localized text and fades the
    # previous selection. The LAN submenu only has synthetic labels.
    label_draw = '                c.A0 = Nfs4Port.Lan.Menu(m, c.S1, 0u, c.SP, row);'
    stock_draw = '''                if (rows == 0x10500u && row < 4u)
                {
                    c.A0 = mem.ReadU32(c.S1 + 0x10u + 4u * row);
                    c.A1 = 10u;
                    c.A2 = 43u + 18u * row;
                    c.A3 = 0u;
                    nfs4_front.Draw__27tMenuItemGoToMenuNFS4Buttoniib(c, m);
                    continue;
                }
'''
    if 'Nfs4Port.Lan.Menu(m, c.S1, 0u, 0u, 0u)' in src:
        if stock_draw not in src:
            insert('Draw__9tMenuNFS4', label_draw, stock_draw + label_draw)
        direct_menu()
        return src
    key = '        nfs4_front.ProcessInput__5tMenu7tPlayerR13tInputKeyTypeR12tMenuCommand(c, m);'
    insert('ProcessInput__9tMenuNFS47tPlayerR13tInputKeyTypeR12tMenuCommand', key, '''#if NFS4_DESKTOP_RENDERER
        {
            uint sound = Nfs4Port.Lan.Menu(m, c.A0, c.A2, 0u, 0u);
            if (sound > 1u)
            {
                c.A0 = sound;
                nfs4_nfs4.AudioCmn_PlayFESFX__Fi(c, m);
            }
            else if (sound == 0u)
                nfs4_front.ProcessInput__5tMenu7tPlayerR13tInputKeyTypeR12tMenuCommand(c, m);
        }
#else
''' + key + '''
#endif''')
    anchor = '        L8001B738: ;'
    insert('Draw__9tMenuNFS4', anchor, anchor + '''
#if NFS4_DESKTOP_RENDERER
        {
            uint rows = Nfs4Port.Lan.Menu(m, c.S1, 0u, 0u, 0u);
            for (uint row = rows & 255u; row < ((rows >> 8) & 255u); ++row)
            {
                mem.WriteU32(c.SP + 0x1Cu, 14u); // Rest position for older renderer libraries.
''' + stock_draw + label_draw + '''
                c.A1 = c.SP + 0x20u;
                c.A2 = 140u;
                c.A3 = mem.ReadU32(c.SP + 0x1Cu);
                nfs4_front.func_8001A158(c, m);
            }
            if ((rows & 0x10000u) != 0u) goto L8001B788;
        }
#else
#endif''')
    word = '        nfs4_nfs4.TextSys_Word__Fi(c, m);'
    insert('func_8001A158', word, '''#if NFS4_DESKTOP_RENDERER
        if (c.A0 == 0x4C414Eu) c.V0 = c.SP + 0xA8u + 0x28u;
        else
#else
#endif
''' + word, 3)
    direct_menu()
    return src
