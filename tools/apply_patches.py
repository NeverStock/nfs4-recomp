import pathlib
import re
import sys

GEN = pathlib.Path(__file__).resolve().parent.parent / "generated" / "nfs4.cs"


def function_span(lines, addr, module):
    # functions are found by address through the dispatch table, so their names (sweep or decomp) don't matter
    prefix = f"[0x{addr:08X}u] = nfs4_{module}."
    entry = next(l for l in lines if prefix in l)
    name = entry.split(prefix, 1)[1].rstrip(",").strip()
    heads = (f"public static void {name}_Orig(", f"public static void {name}(")
    start = next((i for head in heads for i, l in enumerate(lines) if l.strip().startswith(head)))
    end = next(i for i in range(start, len(lines)) if lines[i] == "    }")
    return start, end


def edit(lines, addr, old, new, expected, module="nfs4"):
    start, end = function_span(lines, addr, module)
    name = f"0x{addr:08X}"
    body = "\n".join(lines[start:end + 1])
    if new in body:
        return f"{name}: already applied"
    found = body.count(old)
    if found != expected:
        sys.exit(f"{name}: expected {expected} x '{old}', found {found}. Generated code changed, check the edit.")
    lines[start:end + 1] = body.replace(old, new).split("\n")
    return f"{name}: {found} x '{old}'"


def controller_preferences(lines, log, module):
    def after(addr, prefix, code):
        start, end = function_span(lines, addr, module)
        anchor, = (line for line in lines[start:end] if line.strip().startswith(prefix))
        body = anchor + "\n#if NFS4_DESKTOP_RENDERER\n        " + code + "\n#endif"
        log.append(edit(lines, addr, anchor, body, 1, module))

    if module == "front":
        # Reapply overrides after defaults, after card loads when opening
        # Controller Setup, and before the race stream copies the levels.
        for addr, prefix in ((0x80027668, "c.V1 = 0x00000055u;"),
                             (0x80045AE4, "var mem = (PSMemory)m;"),
                             (0x8002A7B0, "var mem = (PSMemory)m;")):
            after(addr, prefix, "Nfs4Port.ControllerSettings.Restore(m);")
        after(0x80020C54, "L80020CEC: ;",
              "uint oldLevel = Nfs4Port.ControllerSettings.FrontSlider(m, c.S0);")
        after(0x80020C54, "nfs4_front.ProcessInput__24tMenuItemLeftRightSlider",
              "Nfs4Port.ControllerSettings.FrontChanged(m, oldLevel);")
        return

    after(0x800A8540, "L800A8630: ;", "Nfs4Port.ControllerSettings.RaceChanged(m, c.A0);")
    for addr, forward, sound in ((0x800A7F24, "true", "L800A7F90"), (0x800A7FB0, "false", "L800A805C")):
        after(addr, "mem.WriteU32((c.SP + 0x10u), c.RA);",
              f"if (Nfs4Port.ControllerSettings.Step(m, c.A0, {forward})) goto {sound};")

    # Only the second positioned string is a choice value. The callee
    # pushes 0x20 bytes, so the same optional label is at SP+0x34 there.
    after(0x800A82E4, "c.RA = 0x800A8394u;",
          "Nfs4Port.ControllerSettings.PauseChoice(m, c.S1, c.SP + 0x14u);")
    after(0x800A7BA8, "nfs4_nfs4.TextSys_Word__Fi(c, m);",
          "if (mem.ReadU32(c.SP + 0x1Cu) == 0x800A8394u && mem.ReadU8(c.SP + 0x34u) != 0) c.V0 = c.SP + 0x34u;")
    after(0x800A82E4, "nfs4_nfs4.TextSys_Word__Fi(c, m);",
          "if (mem.ReadU8(c.SP + 0x14u) != 0) c.V0 = c.SP + 0x14u;")


def desktop_driving(lines, log):
    # Some reads advance S2 before invoking the device. Remember the slot
    # at the load, then substitute only the sampled value after dispatch.
    def insert(anchor, code, count=1, before=False):
        branch = "#if NFS4_DESKTOP_RENDERER\n" + code + "\n#endif"
        body = branch + "\n" + anchor if before else anchor + "\n" + branch
        log.append(edit(lines, 0x8009CF3C, anchor, body, count))

    insert("        nfs4_nfs4.Device_Update__Fv(c, m);",
           "        var drive = Nfs4Port.RaceControls.Capture();\n        uint driveSlot = 0;")
    insert("        c.A0 = mem.ReadU32(c.S2);", "        driveSlot = c.S2;", 18, before=True)
    insert("        Dispatcher.Call(c, m, c.V0);",
           "        c.V0 = drive.Button(m, driveSlot, c.V0);", 18)
    insert("        L8009DAD4: ;", "        drive.Pedals(m, c.FP, c.S4);")


def desktop_parity_hooks(lines, log):
    # Work on the game's scratch vertex, never the source mesh or simulation.
    def before(addr, anchor, injected):
        log.append(edit(lines, addr, anchor, "#if NFS4_DESKTOP_RENDERER\n" + injected +
                        "\n#endif\n" + anchor, 1))

    def after(addr, anchor, injected):
        log.append(edit(lines, addr, anchor, anchor + "\n#if NFS4_DESKTOP_RENDERER\n" +
                        injected + "\n#endif", 1))

    # Only the live race exits its introduction through this call. Replays
    # and subsequent camera changes keep their own Camera_SetMode paths.
    before(0x800829B8, "        c.RA = 0x80082B5Cu;", """        if (RecompOne.Runtime.Host.HostWindow.GraphicsOptions.StartChaseCamera)
        {
            c.A1 = Nfs4Port.RaceCamera.ChaseMode(m, c.S0, c.V0 + 0x478u);
            RecompOne.Runtime.Pgxp.PgxpCpu.Invalidate(5);
        }""")
    before(0x800C4034, "        mem.WriteU16(c.T0, (ushort)c.V1);", """        if (Nfs4Port.NativePreview.RecessLiner)
        {
            c.V1 = (ushort)Nfs4Port.SurfaceRules.LinerX((short)c.V1);
            RecompOne.Runtime.Pgxp.PgxpCpu.Invalidate(3);
        }""")
    entry = "        var mem = (PSMemory)m;"
    for addr in (0x8009F78C, 0x8009F9BC):
        after(addr, entry, "        Nfs4Port.DesktopPause.Reset();")
    after(0x800DDBB0, "        nfs4_nfs4.VSync_nfs4(c, m);", "        Nfs4Port.DesktopPause.Sample();")
    after(0x8009F290, "        L8009F340: ;", "        Nfs4Port.DesktopPause.Dispatch(c, m);")
    before(0x8009F290, "        mem.WriteU16((c.GP + 0x1886u), (ushort)c.V0);",
           "        c.V0 = (uint)Nfs4Port.UiRules.PauseStep((short)c.S0);\n"
           "        RecompOne.Runtime.Pgxp.PgxpCpu.Invalidate(2);")
    after(0x800A8540, entry, "        uint sliderLimit = mem.ReadU8(c.A0 + 0x10u);")
    for sign, increase in (("-", "false"), ("+", "true")):
        before(0x800A8540, "        { var _s = c.V1; var _t = c.V0; c.V1 = _s " + sign + " _t;",
               f"        c.V0 = Nfs4Port.DesktopPause.Delta(c.V1, sliderLimit, {increase});\n"
               "        RecompOne.Runtime.Pgxp.PgxpCpu.Invalidate(2);")


def vehicle_transforms(lines, log):
    # Preserve the entire original call for console translation and mod hooks.
    start, end = function_span(lines, 0x800B0868, "nfs4")
    if any("DesktopVehicles.PartTransform(" in s for s in lines[start:end]):
        return
    slots = []
    for name in ("transform", "fixedmult"):
        head = next(i for i, s in enumerate(lines) if f"public static void {name}(" in s)
        entry = next(s for s in lines[head:head+6] if "var hook = __HookSlots[" in s)
        slots.append(int(entry.split("[")[1].split("]")[0]))
    call = "        nfs4_nfs4.transform(c, m);"
    for ra in ("0x800B15CCu", "0x800B1638u"):
        i, = [j + 1 for j in range(start, end) if f"c.RA = {ra};" in lines[j]]
        if lines[i] != call:
            sys.exit("Vehicle part transform changed")
        lines[i:i] = ["#if NFS4_DESKTOP_RENDERER",
                      f"        if (__HookSlots[{slots[0]}] != null || __HookSlots[{slots[1]}] != null ||",
                      "            !Nfs4Port.DesktopVehicles.Accepted(Nfs4Port.DesktopVehicles.PartTransform(c, mem), \"PartTransform\"))",
                      "#else", "#endif"]
    log.append("0x800B0868: desktop vehicle part transforms")


def desktop_race_hooks(lines, log):
    vehicle_transforms(lines, log)
    for addr, anchor, call, after in (
        (0x800AFBC4, "L800AFD10: ;", "SelectRivalModel(c, m)", True),
        (0x800B38C0, "nfs4_nfs4.R3DCar_InsertCarFacetZ__FP8Car_tObjP13DRender_tView(c, m);",
         "SelectRivalDetail(c.S0, m)", False)):
        line = "        " + anchor
        hook = f"#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.DesktopRace.{call};\n#else\n#endif"
        log.append(edit(lines, addr, line, line + "\n" + hook if after else hook + "\n" + line, 1))

    def copy_body(address, name, edits):
        start, end = function_span(lines, address, "nfs4")
        body = "\n".join(lines[start + 1:end + 1])
        for old, replacement in edits:
            if body.count(old) != 1:
                sys.exit(f"0x{address:08X}: indexed scene hook changed: {old}")
            body = body.replace(old, replacement)
        return f"    public static void {name}(CpuContext c, IMemory m)\n{body}\n"

    world_draws = (
        "DrawW_DoTrough__FP13DRender_tViewP11tBuildEntry",
        "DrawW_DoLines__FP13DRender_tViewP11tBuildEntryP11Draw_DCache",
    )
    car_draws = (
        "func_800C22E0",
        "DrawC_Prim__FP10matrixtdefP8coorddefP16Transformer_zObjP20Transformer_zOverlayiP13Draw_CarCache",
    )
    helpers = [
        copy_body(0x8007EAF0, "BuildDesktopWorldEffects",
                  [(f"nfs4_nfs4.{name}(c, m);", "") for name in world_draws] +
                  [("nfs4_nfs4.func_8007E71C(c, m);", "Nfs4Port.DesktopRace.SelectWorldChunks(c, m);")]),
        copy_body(0x800B2E30, "BuildDesktopCarEffects",
                  [(f"Nfs4Port.TrackGeometry.DrawCarPart(c, m, nfs4_nfs4.{name});",
                    "Nfs4Port.NativePreview.RenderRacePart(c, m, c.S3);") for name in car_draws]),
        copy_body(0x800B38C0, "BuildDesktopCars", [("nfs4_nfs4.func_800B2E30(c, m);",
                  "Nfs4Port.DesktopRace.BuildCarEffects(c, m);")]),
    ]
    # Vita translates the original calls, while the desktop compiler selects
    # the indexed-scene branches and compiles the separate generated helpers.
    def desktop_only(address, original, replacement):
        branch = f"#if NFS4_DESKTOP_RENDERER\n        {replacement}\n#else\n        {original}\n#endif"
        log.append(edit(lines, address, f"        {original}", branch, 1))

    # Retain the generated slow path, including modded fixed-point operations.
    # The handheld translator discards only the desktop branches.
    for addr, head, tail, function, count in (
            (0x800A2974, "c.V0 = mem.ReadU8((c.S2 + 0x91u));", "L800A2A40: ;", "Advance", 2),
            (0x800ACDF8, "L800ACEE0: ;", "c.A1 = mem.ReadU32((c.S5 + 0x420u));", "ResolveLocal", 18)):
        start, end = function_span(lines, addr, "nfs4")
        if any(f"DesktopVehicles.{function}(" in s for s in lines[start:end]):
            continue
        a, = [i for i in range(start, end) if lines[i].strip().startswith(head)]
        b, = [i for i in range(a, end) if lines[i].strip().startswith(tail)]
        if function == "ResolveLocal":
            a += 1
        original = "\n".join(lines[a:b])
        if original.count("nfs4_nfs4.fixedmult(c, m);") != count or "Interrupts.Poll" in original:
            sys.exit(f"{function}: generated vehicle kernel changed")
        slot = next(i for i, s in enumerate(lines) if "public static void fixedmult(" in s)
        hook = next(s.strip() for s in lines[slot:slot+6] if "var hook = __HookSlots[" in s)
        index = int(hook.split("[")[1].split("]")[0])
        label = "Desktop" + function + "Done"
        lines[b:b] = ["#if NFS4_DESKTOP_RENDERER", f"        {label}: ;", "#else", "#endif"]
        lines[a:a] = ["#if NFS4_DESKTOP_RENDERER",
                      f"        if (__HookSlots[{index}] == null &&",
                      f"            Nfs4Port.DesktopVehicles.{function}(c, mem)) goto {label};",
                      "#else", "#endif"]
        log.append(f"0x{addr:08X}: desktop {function}")

    desktop_only(0x800B42B8, "nfs4_nfs4.StoreImage_nfs4(c, m);",
                 "Nfs4Port.DesktopRace.SampleFlare(c, m);")
    car_halo = "        nfs4_nfs4.Flare_CarShapedHalo__FiP7COORD16N21siP15Draw_FlareCache(c, m);"
    log.append(edit(lines, 0x800C47B4, car_halo,
                    "#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.NativeEffects.CarLight(c, m);\n#else\n" +
                    car_halo + "\n#endif", 2))

    idle = "        goto L800B7E70;\n        L800B7D8C: ;"
    log.append(edit(lines, 0x800B7A20, idle,
                    "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (RecompOne.Runtime.Hle.Display.RaceActive)\n"
                    "            RecompOne.Runtime.Interrupts.IdleUntilTick();\n#else\n#endif\n" + idle, 1))

    for original, replacement in (
        ("BWorld_OnyxBuildFacets__FP13DRender_tView", "BuildWorld"),
        ("Hrz_BuildHorizon__FP13DRender_tView", "BuildHorizon"),
        ("R3DCar_InsertAllListFacet__FP13DRender_tView", "BuildCars"),
    ):
        desktop_only(0x800B3F80, f"nfs4_nfs4.{original}(c, m);", f"Nfs4Port.DesktopRace.{replacement}(c, m);")
    desktop_only(0x8007EFEC, "nfs4_nfs4.func_800BB5B4(c, m);",
                 "Nfs4Port.DesktopRace.TrackPath(m, c.A0);\n        nfs4_nfs4.func_800BB5B4(c, m);")
    # Keep the game's visibility, collision and animation dispatch. Intercept both
    # object leaves before the first write to the legacy geometry builder.
    for address, transformed in ((0x800C8C1C, "true"), (0x800C8F74, "false")):
        entry = "        var mem = (PSMemory)m;"
        log.append(edit(lines, address, entry,
                        "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (Nfs4Port.DesktopRace.SubmitObject(c, m, {transformed})) return;\n"
                        "#else\n#endif\n" + entry, 1))
    for address, halo in ((0x8007E068, "Flare_Halo2__FP13DRender_tViewiiP8coorddefT3P15Draw_FlareCache"),
                          (0x8007E068, "Flare_Halo__FP13DRender_tViewiiP8coorddefP15Draw_FlareCache"),
                          (0x800C8608, "Flare_Halo2__FP13DRender_tViewiiP8coorddefT3P15Draw_FlareCache")):
        desktop_only(address, f"nfs4_nfs4.{halo}(c, m);",
                     f"Nfs4Port.NativeEffects.TrackLight(c, m, nfs4_nfs4.{halo});")
    dest = GEN.with_name("DesktopRaceEffects.cs")
    dest.write_text(
        "using RecompOne.Runtime.Context;\nusing RecompOne.Runtime.Memory;\n"
        "namespace Recompiled;\npublic static partial class nfs4_nfs4\n{\n"
        + "\n".join(helpers) + "}\n", encoding="utf-8")


def native_draw_builders(lines, log, module, builders):
    for address, call in builders:
        entry = "        var mem = (PSMemory)m;"
        branch = (
            "#if NFS4_DESKTOP_RENDERER\n"
            "        if (Nfs4Port.NativeDrawBuilders.Active)\n"
            "        {\n"
            f"            Nfs4Port.NativeDrawBuilders.{call};\n"
            "            return;\n"
            "        }\n"
            "#else\n#endif\n"
        )
        log.append(edit(lines, address, entry, branch + entry, 1, module=module))


def native_draw_clear(lines, log, module, addresses):
    entry = "        var mem = (PSMemory)m;"
    for address in addresses:
        log.append(edit(lines, address, entry, entry + "\n#if NFS4_DESKTOP_RENDERER\n"
                        "        RecompOne.Runtime.Sdk.LibGpu.CountLegacyClear();\n"
                        "        mem.DrawAudit?.WatchOrder(c.A0, c.A1);\n"
                        "        mem.DrawAudit?.RecordClear(c.RA);\n"
                        "#else\n#endif", 1, module=module))


def native_pause_arrows(lines, log):
    # The pause widgets link each arrow into the PS1 draw list *before*
    # calling Hud_BuildGT4. Skip the entire allocation on native backends.
    # Keep the original text measurement, selection checks and slider loop.
    builder = "nfs4_nfs4.Hud_BuildGT4__FP8POLY_GT4P13HudPmx_tShapeiiUl(c, m);"
    native = "Nfs4Port.NativeDrawBuilders.HudPauseArrow(c, m);"
    for address, cursor, links in (
        (0x800A82E4, "c.S0", ("c.A1", "c.T0")),  # left/right choice
        (0x800A865C, "c.A0", ("c.T0", "c.T0")),  # volume slider
    ):
        start, end = function_span(lines, address, "nfs4")
        body = lines[start:end+1]
        if sum(native in line for line in body) == len(links):
            continue
        first = [i for i, line in enumerate(body) if line.strip().startswith(f"{cursor} = mem.ReadU32(c.S4);")]
        calls = [i for i, line in enumerate(body) if line.strip() == builder]
        if len(first) != len(links) or len(calls) != len(links):
            sys.exit(f"0x{address:08X}: pause arrow builder count changed")
        for begin, call, link in reversed(list(zip(first, calls, links))):
            writes = [i for i in range(begin, call) if "mem.WriteU32(c." in body[i]]
            if (len(writes) != 3 or f"mem.WriteU32({link}," not in body[writes[-1]]
                    or "mem.WriteU32(c.S4," not in body[writes[1]]):
                sys.exit(f"0x{address:08X}: pause arrow allocation changed")
            body[call:call] = ["#if NFS4_DESKTOP_RENDERER",
                f"        if (Nfs4Port.NativeDrawBuilders.Active) {native}", "        else", "#endif"]
            body[writes[-1]+1:writes[-1]+1] = ["#if NFS4_DESKTOP_RENDERER", "        }", "#endif"]
            body[begin:begin] = ["#if NFS4_DESKTOP_RENDERER",
                "        if (!Nfs4Port.NativeDrawBuilders.Active)", "        {", "#endif"]
        lines[start:end+1] = body
        log.append(f"0x{address:08X}: direct pause arrows")


def native_hud_elements(lines, log):
    native_pause_arrows(lines, log)
    # Keep the game's in-place layout and animation data for the fixed HUD elements.
    # Each old two-store insertion becomes one draw using the element's visible fields.
    specs = {
        0x800D51F8: (
            ("L800D5324: ;", "c.A0", "c.A3", "Sprite(c, m, c.A0)"),
            ("L800D5380: ;", "c.A0", "c.A3", "Sprite(c, m, c.A0)"),
            ("L800D5380: ;", "c.S5", "c.A1", "Panel(c, m, c.S5, shaded: true, clock: false)"),
            ("L800D5380: ;", "c.S6", "c.A1", "Panel(c, m, c.S6, shaded: false, clock: false)"),
            ("L800D5550: ;", "c.A0", "c.A2", "Sprite(c, m, c.A0)"),
            ("L800D55B0: ;", "(c.S3 + 0xC8u)", "c.A1", "Sprite(c, m, c.S3 + 0xc8)"),
            ("L800D5600: ;", "c.S1", "c.A0", "Sprite(c, m, c.S1)"),
            ("L800D5748: ;", "c.S0", "c.A0", "Sprite(c, m, c.S0)"),
            ("L800D57A8: ;", "(c.S3 + 0xC8u)", "c.A1", "Sprite(c, m, c.S3 + 0xc8)"),
            ("L800D57F8: ;", "c.S0", "c.A0", "Sprite(c, m, c.S0)"),
            ("L800D58B0: ;", "c.A0", "c.A2", "Sprite(c, m, c.A0)"),
            ("L800D5910: ;", "(c.S3 + 0xC8u)", "c.A1", "Sprite(c, m, c.S3 + 0xc8)"),
            ("L800D5960: ;", "c.S1", "c.A0", "Sprite(c, m, c.S1)"),
            ("L800D59AC: ;", "(c.S5 + 0x48u)", "c.A1", "Panel(c, m, c.S5 + 0x48, shaded: true, clock: true)"),
            ("L800D59AC: ;", "(c.S6 + 0x48u)", "c.A1", "Panel(c, m, c.S6 + 0x48, shaded: false, clock: true)"),
        ),
        0x800D8EA4: (
            ("RaceHud.EndGroup(m, m.ReadU32(0x8011486c) > 1 ? 1 : 0);", "c.A0", "c.A1", "TexturePage(m, 2)"),
            ("RaceHud.EndGroup(m, m.ReadU32(0x8011486c) > 1 ? 1 : 0);", "(c.S4 + 0x14u)", "c.A1", "Sprite(c, m, c.S4 + 0x14)"),
            ("L800D962C: ;", "c.A0", "c.A1", "Sprite(c, m, c.A0)"),
            ("L800D96B8: ;", "c.A0", "c.A1", "TexturePage(m, 3)"),
            ("L800D9758: ;", "c.A0", "c.A1", "TexturePage(m, 2)"),
        ),
        0x800D7E24: (
            ("L800D7FCC: ;", "(c.A0 + 0x474u)", "c.T0", "Sprite(c, m, c.A0 + 0x474)"),
            ("L800D8030: ;", "c.A3", "c.T0", "Sprite(c, m, c.A3)"),
            ("L800D8030: ;", "(c.A0 + 0x460u)", "c.A2", "Sprite(c, m, c.A0 + 0x460)"),
            ("L800D8030: ;", "(c.A0 - 0x8E4u)", "c.A2", "TexturePage(m, 3)"),
            ("L800D8030: ;", "(c.A0 - 0x944u)", "c.A2", "TexturePage(m, 2)"),
        ),
        0x800D5A44: (
            ("L800D5B58: ;", "c.A0", "c.A1", "Sprite(c, m, c.A0)"),
            ("L800D5BB4: ;", "c.A0", "c.A3", "Sprite(c, m, c.A0)"),
            ("L800D5BB4: ;", "(c.S0 + 0x24u)", "c.A1", "Panel(c, m, c.S0 + 0x24, shaded: true, clock: false)"),
            ("L800D5BB4: ;", "(c.S1 + 0x18u)", "c.A1", "Panel(c, m, c.S1 + 0x18, shaded: false, clock: false)"),
            ("L800D5D2C: ;", "c.A0", "c.A3", "Sprite(c, m, c.A0)"),
            ("L800D5D88: ;", "c.A0", "c.A3", "Sprite(c, m, c.A0)"),
            ("L800D5D88: ;", "(c.S0 + 0x6Cu)", "c.A1", "Panel(c, m, c.S0 + 0x6c, shaded: true, clock: false)"),
            ("L800D5D88: ;", "(c.S1 + 0x30u)", "c.A1", "Panel(c, m, c.S1 + 0x30, shaded: false, clock: false)"),
            ("L800D5F70: ;", "c.A0", "c.A1", "Sprite(c, m, c.A0)"),
            ("0x800D5FE8u;", "(c.S5 + 0x320u)", "c.A1", "Sprite(c, m, c.S5 + 0x320)"),
            ("L800D608C: ;", "(c.S5 + 0x3C0u)", "c.A0", "Sprite(c, m, c.S5 + 0x3c0)"),
            ("L800D60C0: ;", "(c.S5 + 0x3ACu)", "c.A0", "Sprite(c, m, c.S5 + 0x3ac)"),
            ("L800D6108: ;", "(c.V1 + 0x30Cu)", "c.A2", "Sprite(c, m, c.V1 + 0x30c)"),
            ("L800D6174: ;", "(c.S5 + 0x3E8u)", "c.A0", "Sprite(c, m, c.S5 + 0x3e8)"),
            ("L800D61D4: ;", "(c.S5 + 0x3D4u)", "c.A0", "Sprite(c, m, c.S5 + 0x3d4)"),
            ("L800D6578: ;", "c.S5", "c.A1", "Sprite(c, m, c.S5)"),
        ),
    }
    active = "Nfs4Port.NativeDrawBuilders.Active"
    for address, sites in specs.items():
        start, end = function_span(lines, address, "nfs4")
        body = lines[start:end+1]
        if any("Nfs4Port.NativeHudElements." in line for line in body):
            continue
        replacements = {}
        for marker, element, owner, call in sites:
            begin = next((i for i, line in enumerate(body) if marker in line), -1)
            first = next((i for i in range(begin+1, len(body)) if f"mem.WriteU32({element}, " in body[i]), -1)
            second = next((i for i in range(first+1, len(body)) if f"mem.WriteU32({owner}, " in body[i]), -1)
            if begin < 0 or first < 0 or first - begin > 60 or second < 0 or second - first > 24:
                sys.exit(f"0x{address:08X}: fixed HUD link changed at {marker} ({element})")
            if first in replacements:
                sys.exit(f"0x{address:08X}: overlapping fixed HUD links at {marker}")
            replacements[first] = ["#if NFS4_DESKTOP_RENDERER",
                f"        if ({active}) Nfs4Port.NativeHudElements.{call};", "        else", "#else", "#endif"]
            replacements[second] = ["#if NFS4_DESKTOP_RENDERER", f"        if (!{active})", "#else", "#endif"]
        for i, branch in sorted(replacements.items(), reverse=True):
            body[i:i] = branch
        lines[start:end+1] = body
        log.append(f"0x{address:08X}: {len(sites)} direct fixed HUD draw sites")

    for address, callee, draw, allocators, post_stores in (
        (0x800D6C40, "Hud_BuildF4__FP7POLY_F4iiiiiUl", "HudWingmanPanel(c, m)",
         (("c.A0", "c.T2", "c.A3"), ("c.A0", "c.S3", "c.T0"), ("c.A0", "c.T3", "c.T0")), ()),
        (0x800D8B84, "Hud_BuildGT4__FP8POLY_GT4P13HudPmx_tShapeiiUl", "HudClockDigit(c, m)",
         (("c.S1", "c.T3", "c.A1"), ("c.S1", "c.T3", "c.T0")), (0x1c, 0x28)),
    ):
        start, end = function_span(lines, address, "nfs4")
        body = lines[start:end+1]
        if any(f"NativeDrawBuilders.{draw}" in line for line in body):
            continue
        calls = [i for i, line in enumerate(body) if line.strip() == f"nfs4_nfs4.{callee}(c, m);"]
        if len(calls) != len(allocators):
            sys.exit(f"0x{address:08X}: transient HUD builder count changed")
        for end_call, stores in reversed(list(zip(calls, allocators))):
            old = body[end_call]
            body[end_call:end_call+1] = ["#if NFS4_DESKTOP_RENDERER",
                f"        if ({active}) Nfs4Port.NativeDrawBuilders.{draw};",
                "        else", old, "#else", old, "#endif"]
            i = end_call
            for address_register in reversed(stores):
                store = next((j for j in range(i-1, max(0, i-44), -1)
                              if f"mem.WriteU32({address_register}, " in body[j]), -1)
                if store < 0:
                    sys.exit(f"0x{address:08X}: transient HUD link changed at {address_register}")
                body[store:store] = ["#if NFS4_DESKTOP_RENDERER", f"        if (!{active})", "#else", "#endif"]
                i = store
        for offset in post_stores:
            matches = [i for i,line in enumerate(body) if f"mem.WriteU32((c.S1 + 0x{offset:X}u)," in line]
            if len(matches) != (3 if offset == 0x1c else 2):
                sys.exit(f"0x{address:08X}: clock shading changed")
            for i in reversed(matches):
                body[i:i] = ["#if NFS4_DESKTOP_RENDERER", f"        if (!{active})", "#else", "#endif"]
        lines[start:end+1] = body
        log.append(f"0x{address:08X}: {len(calls)} direct transient HUD draw sites")

    address = 0x800CC7F0
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if not any("NativeHudElements.TexturePage" in line for line in body):
        first = body.index("        L800CC8BC: ;") + 1
        last = body.index("        nfs4_nfs4.SetDrawMode_nfs4(c, m);", first)
        body[first:last+1] = ["#if NFS4_DESKTOP_RENDERER",
            f"        if ({active}) Nfs4Port.NativeHudElements.TexturePage(m, m.ReadU16(c.GP + 0x1314));",
            "        else", "#else", "#endif", "        {"] + body[first:last+1] + ["        }"]
        lines[start:end+1] = body
    log.append(f"0x{address:08X}: direct font draw state")

    for address, call, returns_bool in (
        (0x800D2B6C, "TryDefineSprite(c, m)", True),
        (0x800D3208, "DefinePanel(c, m, shaded: false)", False),
        (0x800D32AC, "DefinePanel(c, m, shaded: true)", False),
    ):
        entry = "        var mem = (PSMemory)m;"
        condition = active + (f" && Nfs4Port.NativeHudElements.{call}" if returns_bool else "")
        body = "return;" if returns_bool else f"{{ Nfs4Port.NativeHudElements.{call}; return; }}"
        log.append(edit(lines, address, entry,
                        f"#if NFS4_DESKTOP_RENDERER\n        if ({condition}) {body}\n#else\n#endif\n" + entry, 1))

    address = 0x800D2CD8
    start, end = function_span(lines, address, "nfs4")
    first = next(line for line in lines[start:end+1] if "mem.WriteU8((c.S1 + 0x3u), " in line)
    log.append(edit(lines, address, first,
                    f"#if NFS4_DESKTOP_RENDERER\n        if (!{active})\n#else\n#endif\n" + first, 1))
    color = next(line for line in lines[start:end+6] if line.startswith("        mem.WriteU32((c.S1 + 0x4u), c.V0);"))
    log.append(edit(lines, address, color, f"#if NFS4_DESKTOP_RENDERER\n        if ({active}) c.V0 &= 0x01ffffffu;\n"
                    "#else\n#endif\n" + color, 1))

    address = 0x800D7E24
    for dest, value in (("(c.V0 + 0x400u)", "A1"), ("(c.A0 + 0x464u)", "A1"), ("(c.A2 + 0x478u)", "V0")):
        start, end = function_span(lines, address, "nfs4")
        old = next(line for line in lines[start:end+1] if line.startswith(f"        mem.WriteU32({dest}, c.{value});"))
        log.append(edit(lines, address, old, f"#if NFS4_DESKTOP_RENDERER\n        if ({active})\n"
                        f"            mem.WriteU32({dest}, c.{value} & 0x01ffffffu);\n        else\n"
                        "#else\n#endif\n" + old, 1))


def native_hud_views(lines, log):
    def hook(address, needle, desktop, after=False, expected=1):
        branch = "#if NFS4_DESKTOP_RENDERER\n" + desktop + "\n#else\n#endif"
        log.append(edit(lines, address, needle, (needle + "\n" + branch if after else branch + "\n" + needle),
                        expected))

    def replace_call(address, name, condition, call=None, expected=1):
        old = "        nfs4_nfs4." + name + "(c, m);"
        desktop = f"        if ({condition})\n"
        if call:
            desktop += f"            {call};\n        else\n    {old}"
        else:
            desktop += f"    {old}"
        log.append(edit(lines, address, old, "#if NFS4_DESKTOP_RENDERER\n" + desktop +
                        "\n#else\n" + old + "\n#endif", expected))

    view = "Nfs4Port.NativeHudViews"
    active = "Nfs4Port.NativeDrawBuilders.Active"
    hook(0x800BEE9C, "        var mem = (PSMemory)m;",
         f"        if ({active}) {{ {view}.QueueViewSetup(c, m); return; }}")
    hook(0x800BF044, "        var mem = (PSMemory)m;",
         f"        Nfs4Port.NativeDrawBuilders.CheckFrameBackend();\n        {view}.BeginFrame();\n"
         "        RecompOne.Runtime.Sdk.LibGpu.BeginNativeFrame();\n"
         "        mem.DrawAudit?.BeginFrame();", after=True)
    start, end = function_span(lines, 0x800BF044, "nfs4")
    arena_end = next(line for line in lines[start:end+1] if "mem.WriteU32((c.GP + 0x126Cu), c.V0);" in line)
    hook(0x800BF044, arena_end, "        mem.DrawAudit?.WatchArena(mem.ReadU32(0x1f800004), c.V0);", after=True)
    frame_clear = "        nfs4_nfs4.ClearOTagR_nfs4(c, m);"
    log.append(edit(lines, 0x800BF044, frame_clear, f"""#if NFS4_DESKTOP_RENDERER
        if ({active})
        {{
            mem.DrawAudit?.WatchOrder(c.A0, c.A1);
            if (!{view}.OwnsView(m, c.S1 - 1))
                RecompOne.Runtime.Sdk.LibGpu.PrepareNativePass(c.S1 - 1, c.A0, c.A1);
        }}
        else
#else
#endif
{frame_clear}""", 1))
    hook(0x800BF0F0, "        L800BF1B0: ;", "        mem.DrawAudit?.EndFrame();", after=True)
    hook(0x800DDBB0, "        Nfs4Port.Enhancements.DrawView(c, m, true);",
         "        mem.DrawAudit?.EndFrame();", after=True)
    hook(0x800BEDAC, "        L800BEE94: ;",
         f"        {view}.BeginHud(c, m);", after=True)
    hook(0x800D840C, "        c.RA = 0x800D84DCu;",
         f"        if ({view}.TryRenderMap(c, m)) goto L800D864C;")
    hook(0x800D981C, "        c.RA = 0x800D98A8u;",
         f"        if ({view}.TryRenderTach(c, m)) goto L800D98F8;")

    # The game still computes map-marker coordinates, visibility and colours.
    # Native marker batches bypass the two inline allocator/link sequences.
    address = 0x800D66BC
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if not any("NativeMarkerTint" in line for line in body):
        for begin_label, last, shortcut, label in (
            ("L800D6828: ;", "goto L800D68B8;", [
                "c.V0 = mem.ReadU32(c.S4);",
                "if ((mem.ReadU32(c.V0 + 0x570u) & 2u) == 0) goto L800D68B8;",
            ], "NativeMarkerTint"),
            ("L800D6A38: ;", "mem.WriteU32(c.A2, c.V0);", [
                "c.A0 = mem.ReadU32(c.S6);",
                "c.V1 = mem.ReadU32(c.A0 + 0x260u);",
            ], "NativeMarkerFlags"),
        ):
            begin = next(i for i, line in enumerate(body) if line.strip() == begin_label)
            finish = next(i for i in range(begin, len(body)) if body[i].strip().startswith(last))
            if label == "NativeMarkerTint":
                finish += 2
                if "mem.WriteU32(c.A1, c.V0);" not in body[finish]:
                    sys.exit("Map marker allocation changed")
            body[finish+1:finish+1] = ["#if NFS4_DESKTOP_RENDERER", f"        {label}: ;", "#else", "#endif"]
            branch = ["#if NFS4_DESKTOP_RENDERER", f"        if ({view}.Capturing)", "        {"]
            branch += ["            " + line for line in shortcut]
            branch += [f"            goto {label};", "        }", "#else", "#endif"]
            body[begin+1:begin+1] = branch
        lines[start:end+1] = body
    replace_call(address, "Hud_BuildSprite__FP4SPRTiiiUli", f"{view}.Capturing", f"{view}.DrawMarker(c, m)", 2)

    address = 0x800D771C
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if not any("NativeRadarTint" in line for line in body):
        for first, last, label, desktop in (
            ("c.A2 = mem.ReadU32(c.S3);", "        mem.WriteU32(c.A1, c.V1);", "NativeRadarTint", [
                "if (mem.ReadU32(0x8013ea9cu) != 0) goto L800D7C48;",
            ]),
            ("c.T8 = 0xFF000000u;", "        mem.WriteU32(c.S5, c.V0);", "NativeRadarKind", [
                "if ((mem.ReadU32(mem.ReadU32(c.S1) + 0x260u) & 4u) == 0) goto L800D7D98;",
            ]),
        ):
            begin = next(i for i, line in enumerate(body) if line.strip().startswith(first))
            finish = next(i for i in range(begin, len(body)) if body[i].startswith(last))
            body[finish+1:finish+1] = ["#if NFS4_DESKTOP_RENDERER", f"        {label}: ;", "#else", "#endif"]
            body[begin:begin] = ["#if NFS4_DESKTOP_RENDERER", f"        if ({view}.Capturing)", "        {",
                                  *("            " + cmd for cmd in desktop), f"            goto {label};",
                                  "        }", "#else", "#endif"]
        lines[start:end+1] = body
    replace_call(address, "Hud_BuildSprite__FP4SPRTiiiUli", f"{view}.Capturing", f"{view}.DrawMarker(c, m)", 2)

    hook(0x800D4A68, "        L800D4BF0: ;",
         f"        if ({view}.Capturing)\n        {{\n"
         f"            {view}.TachNeedle(c, m);\n            goto NativeTachDone;\n        }}", after=True)
    hook(0x800D4A68, "        c.RA = mem.ReadU32((c.SP + 0x54u));", "        NativeTachDone: ;")

    # The standalone native views apply immutable material templates directly.
    for ra, name in ((0x800D39DC, "Hud_BuildMapMirrorFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli"),
                     (0x800D3A10, "Hud_BuildFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli"),
                     (0x800D3A40, "Hud_BuildFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli"),
                     (0x800D3A60, "Hud_BuildMirrorFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli"),
                     (0x800D3A80, "Hud_BuildFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli"),
                     (0x800D3A9C, "Hud_BuildMirrorFT4__FP8POLY_FT4P13HudPmx_tShapeiiUli")):
        start, end = function_span(lines, 0x800D3720, "nfs4")
        line = next(line for line in lines[start:end+1] if line.strip().startswith(f"c.RA = 0x{ra:08X}u;"))
        old = line + f"\n        nfs4_nfs4.{name}(c, m);"
        log.append(edit(lines, 0x800D3720, old, "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (!{active})\n        {{\n{old}\n        }}\n#else\n{old}\n#endif", 1))
    start, end = function_span(lines, 0x800D3C00, "nfs4")
    line = next(line for line in lines[start:end+1] if line.strip().startswith("c.RA = 0x800D3DD0u;"))
    old = line + "\n        nfs4_nfs4.Hud_BuildSprite2__FP4SPRTiii(c, m);"
    log.append(edit(lines, 0x800D3C00, old,
                    f"#if NFS4_DESKTOP_RENDERER\n        if (!{active})\n        {{\n{old}\n        }}\n"
                    f"#else\n{old}\n#endif", 1))
    size = next(line for line in lines[start:end+12] if line.strip().startswith("mem.WriteU32((c.S5 + 0x38u), c.V0);"))
    log.append(edit(lines, 0x800D3C00, size, f"#if NFS4_DESKTOP_RENDERER\n        if (!{active})\n"
                    f"        {{\n{size}\n        }}\n#else\n{size}\n#endif", 1))
    for return_address in (0x800D3C78, 0x800D3C90):
        start, end = function_span(lines, 0x800D3C00, "nfs4")
        line = next(line for line in lines[start:end+1] if line.strip().startswith(f"c.RA = 0x{return_address:08X}u;"))
        old = line + "\n        nfs4_nfs4.SetDrawMode_nfs4(c, m);"
        log.append(edit(lines, 0x800D3C00, old,
                        f"#if NFS4_DESKTOP_RENDERER\n        if (!{active})\n        {{\n"
                        f"{old}\n        }}\n#else\n{old}\n#endif", 1))


def native_hud_speed(lines, log):
    address = 0x800D5A44
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if any("NativeDrawBuilders.HudSpeedDigit" in line for line in body):
        return
    calls = [i for i, line in enumerate(body)
             if "nfs4_nfs4.Hud_BuildGT4__FP8POLY_GT4P13HudPmx_tShapeiiUl(c, m);" in line]
    if len(calls) != 3:
        sys.exit("Speed digit builder changed")
    for call in reversed(calls):
        gradient_stores = [i for i in range(call+1, call+6)
                           if re.search(r"mem.WriteU32\(\(c.S1 \+ 0x(?:28|1C)u\), c.T8\)", body[i])]
        if len(gradient_stores) != 2 or "mem.ReadU32((c.SP + 0x20u))" not in body[call+1]:
            sys.exit("Speed digit gradient changed")
        store_start = max(i for i in range(call) if "c.T6 = 0xFF000000u;" in body[i]
                          or "c.T2 = 0xFF000000u;" in body[i])
        stores = [i for i in range(store_start, call)
                  if re.match(r"\s*mem.WriteU32\(c\.(?:S1|T[023]|V1),", body[i])]
        if len(stores) != 3:
            sys.exit("Speed digit allocation changed")
        for i in reversed(gradient_stores):
            body[i:i+1] = ["#if NFS4_DESKTOP_RENDERER",
                           "        if (!Nfs4Port.NativeDrawBuilders.Active)",
                           "        {", body[i], "        }", "#else", body[i], "#endif"]
        body[call:call+1] = [
            "#if NFS4_DESKTOP_RENDERER",
            "        if (Nfs4Port.NativeDrawBuilders.Active) Nfs4Port.NativeDrawBuilders.HudSpeedDigit(c, m);",
            "        else",
            "        {", body[call], "        }",
            "#else", body[call], "#endif",
        ]
        for i in reversed(stores):
            body[i:i+1] = ["#if NFS4_DESKTOP_RENDERER",
                           "        if (!Nfs4Port.NativeDrawBuilders.Active)",
                           "        {", body[i], "        }", "#else", body[i], "#endif"]
    lines[start:end+1] = body
    log.append("0x800D5A44: three direct speed-digit draws")


def native_effects(lines, log):
    def branch(address, marker, call, label):
        block = (f"#if NFS4_DESKTOP_RENDERER\n"
                 f"        if (Nfs4Port.NativeDrawBuilders.Active)\n        {{\n"
                 f"            Nfs4Port.NativeEffects.{call};\n            goto {label};\n        }}\n"
                 "#else\n#endif")
        log.append(edit(lines, address, marker, marker + "\n" + block, 1))

    start, end = function_span(lines, 0x800CD118, "nfs4")
    layer = next(line for line in lines[start:end+1] if "c.A1 = c.T6 << 2;" in line)
    branch(0x800CD118, layer, "FlareSpike(c, m)", "L800CD30C")

    branch(0x800E4628, "        L800E48A8: ;", "WeatherBlend(m)", "L800E4910")
    branch(0x800B4740, "        L800B47A0: ;", "DepthOfFieldBlend(c, m)", "L800B4904")

    for address, call in ((0x800C4E6C, "DividedShadow(c, m)"),
                          (0x800E4178, "Rain(c, m)"), (0x800E433C, "RainSplash(c, m)"),
                          (0x800D1164, "LightningGlow(c, m)"), (0x800D1710, "SkyDither(c, m)"),
                          (0x800CCA10, "FlareTriangle(c, m)"), (0x800CEC24, "FlareRay(c, m)"),
                          (0x800CF0AC, "FlareBeam(c, m)"), (0x800CF224, "FlareOpaqueQuad(c, m)"),
                          (0x800CF2C8, "FlareRingQuad(c, m)"),
                          (0x800DE1A4, "AdditiveEffect(c, m)"),
                          (0x800B4578, "StampImage(c, m)")):
        start, end = function_span(lines, address, "nfs4")
        entry = "        var mem = (PSMemory)m;"
        log.append(edit(lines, address, entry, "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (Nfs4Port.NativeDrawBuilders.Active) {{ Nfs4Port.NativeEffects.{call}; return; }}\n"
                        "#else\n#endif\n" + entry, 1))

    for address, entry, call, resume in (
        (0x800CCB74, "c.A1 = c.T7 << 2;", "FlareFan(c, m, c.T6, c.T4, c.T7)", "L800CCCD8"),
        (0x800CD3F4, "c.A1 = c.T6 << 2;", "FlareFan(c, m, c.T5, m.ReadU32(c.GP + 0x1318), c.T6)", "L800CD508"),
        (0x800CD5C8, "c.A1 = c.T6 << 2;", "FlareFan(c, m, c.T5, m.ReadU32(c.GP + 0x1318), c.T6)", "L800CD6DC"),
        (0x800CCD94, "c.A3 = (uint)(short)mem.ReadU16(c.T4);", "FlareOctagonSpikes(c, m)", "L800CCFA4"),
        (0x800CE290, "L800CEB5C: ;", "HaloMode(c, m, restore: true)", "L800CEBD0"),
    ):
        start, end = function_span(lines, address, "nfs4")
        marker = next(line for line in lines[start:end+1] if entry in line)
        branch(address, marker, call, resume)
    address = 0x800CE290
    start, end = function_span(lines, address, "nfs4")
    marker = next("\n".join(lines[i-2:i+1]) for i, line in enumerate(lines[start:end+1], start)
                  if line.startswith("        c.T3 = 0x1F800000u;") and "goto L800CE5E0;" in lines[i-2])
    branch(address, marker, "HaloMode(c, m, restore: false)", "L800CE5E0")
    branch(0x800CD8B8, "        L800CE1F0: ;",
           "FlareMode(m, (c.S4 & 0x40) != 0 ? (ushort)0x320 : (ushort)0x120, c.FP)", "L800CE260")

    call = "        nfs4_nfs4.func_800C7BC8(c, m);"
    log.append(edit(lines, 0x800CB280, call, "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativeDrawBuilders.Active) Nfs4Port.NativeEffects.BuildSpikeBelt(c, m);\n"
                    "        else\n#else\n#endif\n" + call, 1))
    label = "        L800C76C8: ;\n"
    start, end = function_span(lines, 0x800C7288, "nfs4")
    marker = next(label + lines[i+1] for i in range(start, end) if lines[i] + "\n" == label)
    log.append(edit(lines, 0x800C7288, marker, marker + "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativeEffects.DrawingSpikeBelt)\n        {\n"
                    "            Nfs4Port.NativeEffects.SpikeBeltQuad(c, m);\n"
                    "            goto L800C7BA0;\n        }\n#else\n#endif", 1))

    address = 0x800DE39C
    start, end = function_span(lines, address, "nfs4")
    for offsets, tint, blend in ((("88", "90"), "6C", 1), (("80", "88"), "64", 2)):
        second, third = offsets
        call = (f"Nfs4Port.NativeEffects.SouffleRibbon(c, m, c.SP + 0x{second}, "
                f"c.SP + 0x{third}, m.ReadU32(c.SP + 0x{tint}), {blend});")
        if any(call in line for line in lines[start:end+1]):
            continue
        # RTPS already projected the second corner. Intercept the write of that
        # coordinate, retaining the original visibility test ahead of it.
        marker = next("\n".join(lines[i-1:i+3]) for i in range(start+1, end-2)
                      if "PgxpCpu.Swc2(14, c.V0, _sw);" in lines[i]
                      and f"c.V1 = c.SP + 0x{second}u;" in lines[i+1]
                      and f"c.V0 = c.SP + 0x{third}u;" in lines[i+2])
        # Insert before the first write so no partially formed quad reaches RAM.
        original = marker.split("\n", 1)[0]
        replacement = original + "\n#if NFS4_DESKTOP_RENDERER\n"
        replacement += ("        if (Nfs4Port.NativeDrawBuilders.Active)\n        {\n"
                        f"            {call}\n"
                        "            goto L800DF228;\n        }\n#else\n#endif\n" + marker.split("\n", 1)[1])
        log.append(edit(lines, address, marker, replacement, 1))
        start, end = function_span(lines, address, "nfs4")
    marker = next("\n".join(lines[i-2:i+1]) for i in range(start+2, end)
                  if lines[i].startswith("        c.T1 = 0x1F800000u;") and "Gte.Rtps" in lines[i-1])
    branch(address, marker, "SouffleQuad(c, m)", "L800DF228")

    address = 0x800C9DFC
    start, end = function_span(lines, address, "nfs4")
    entry = "        int corner = 0; float worldScale = 0.0625f;"
    log.append(edit(lines, address, entry, entry + "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        RecompOne.Runtime.Hle.HleVertex skidStart = default;\n#else\n#endif", 1))
    start, end = function_span(lines, address, "nfs4")
    packet_begin = next(i for i in range(start, end) if lines[i].startswith("        c.A2 = 0x1F800000u;"))
    if "skidStart = Nfs4Port.NativeEffects.CaptureSkidStart();" not in "\n".join(lines[start:end]):
        begin = "\n".join(lines[packet_begin:packet_begin+4])
        log.append(edit(lines, address, begin, "#if NFS4_DESKTOP_RENDERER\n"
                        "        if (Nfs4Port.NativeDrawBuilders.Active) skidStart = Nfs4Port.NativeEffects.CaptureSkidStart();\n"
                        "        else\n#else\n#endif\n        {\n" + begin + "\n        }", 1))
    label = "        L800CA198: ;"
    log.append(edit(lines, address, label, label + "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativeDrawBuilders.Active)\n        {\n"
                    "            if (Nfs4Port.NativeEffects.Skidmark(c, m, skidStart)) goto L800CA340;\n"
                    "            goto L800CA350;\n        }\n#else\n#endif", 1))

    address = 0x800CECD0
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if not any("NativeEffects.FlareMode" in line for line in body):
        blocks = (
            ("c.T0 = mem.ReadU32(c.T0);", "0x120"),
            ("c.T0 = c.S4 << 2;", "0x320"),
        )
        for marker, mode in reversed(blocks):
            matches = [i for i, line in enumerate(body) if marker in line]
            if len(matches) != 1:
                sys.exit(f"Halo mode entry changed: {marker}")
            first = matches[0]
            last = body.index("        nfs4_nfs4.SetDrawMode_nfs4(c, m);", first)
            body[first:last+1] = ["#if NFS4_DESKTOP_RENDERER",
                f"        if (Nfs4Port.NativeDrawBuilders.Active) Nfs4Port.NativeEffects.FlareMode(m, {mode}, c.S4);",
                "        else", "#else", "#endif", "        {"] + body[first:last+1] + ["        }"]
        lines[start:end+1] = body
    log.append(f"0x{address:08X}: direct halo draw state")

    # Projection, clipping and the authored sky colours stay with the game.
    # Bypass allocation and linking at the three places where a culled-in tile is emitted.
    for address, marker, call, resume in (
        (0x800D1798, "        L800D1BC0: ;", "DrawDomePanel", "L800D1E68"),
        (0x800D207C, "        { var _v = c.A2; c.A2 = c.A2 | 0x0004u;", "DrawHorizonPanel", "L800D26D0"),
        (0x800D1EC0, "        { var _v = c.S3; c.A1 = c.S3 << 2;", "DrawStar", "L800D2044"),
    ):
        start, end = function_span(lines, address, "nfs4")
        candidates = [line for line in lines[start:end+1] if line.startswith(marker)]
        if len(candidates) != 1:
            sys.exit(f"0x{address:08X}: sky draw entry changed: {marker}")
        original = candidates[0]
        native = ("#if NFS4_DESKTOP_RENDERER\n"
                  "        if (Nfs4Port.NativeDrawBuilders.Active)\n"
                  "        {\n"
                  f"            Nfs4Port.NativeSky.{call}(c, m);\n"
                  f"            goto {resume};\n"
                  "        }\n#else\n#endif")
        replacement = original + "\n" + native if original.strip().endswith(": ;") else native + "\n" + original
        log.append(edit(lines, address, "\n" + original, "\n" + replacement, 1))

    address = 0x800CFF30
    start, end = function_span(lines, address, "nfs4")
    body = lines[start:end+1]
    if not any("NativeSky.SetSunBlend" in line for line in body):
        boundary = "        nfs4_nfs4.SetDrawMode_nfs4(c, m);"
        selectors = [i for i, line in enumerate(body) if "c.T0 = c.S0 << 2;" in line]
        if len(selectors) != 2 or body.count(boundary) != 2:
            sys.exit("Sun blend state blocks changed")
        for i in reversed(selectors):
            end_of_block = body.index(boundary, i)
            body[i:end_of_block+1] = ["#if NFS4_DESKTOP_RENDERER",
                "        if (Nfs4Port.NativeDrawBuilders.Active) Nfs4Port.NativeSky.SetSunBlend(c, m);",
                "        else", "#else", "#endif", "        {"] + body[i:end_of_block+1] + ["        }"]
        lines[start:end+1] = body
    log.append(f"0x{address:08X}: direct sun blend state")

    address = 0x800E3FC8
    branch(address, "        RecompOne.Runtime.Gte.Rtpt(12, false);", "Snow(c, m)", "NativeSnowDone")
    start, end = function_span(lines, address, "nfs4")
    epilogue = next(line for line in lines[start:end+1] if "c.SP = c.SP + 0x20u;" in line)
    log.append(edit(lines, address, epilogue,
                    "#if NFS4_DESKTOP_RENDERER\n        NativeSnowDone: ;\n#else\n#endif\n" + epilogue, 1))

    branch(0x800C4C68, "        RecompOne.Runtime.Gte.Rtps(12, false);", "CarShadow(c, m)", "L800C4E54")

    address = 0x800C5914
    start, end = function_span(lines, address, "nfs4")
    begin = next(i for i in range(start, end) if lines[i].strip() == "L800C5C7C: ;")
    project = next(i for i in range(begin, end) if lines[i].strip() == "RecompOne.Runtime.Gte.Rtps(12, false);")
    branch(address, "\n".join(lines[begin:project+1]), "ShowroomQuad(c, m)", "L800C5D80")

    address = 0x800C5590
    branch(address, "        RecompOne.Runtime.Gte.Rtpt(12, false);", "Spotlight(c, m)", "L800C5888")
    start, end = function_span(lines, address, "nfs4")
    set_mode = "        nfs4_nfs4.SetDrawMode_nfs4(c, m);"
    initialize = next(line for line in lines[start:end+1] if line.strip().startswith("c.A3 = 0u;"))
    marker = set_mode + "\n" + initialize
    log.append(edit(lines, address, marker, set_mode +
                    "\n#if NFS4_DESKTOP_RENDERER\n        NativeSpotVertices: ;\n#else\n#endif\n" +
                    initialize, 1))
    start, end = function_span(lines, address, "nfs4")
    prefix = next(i for i in range(start, end) if lines[i].strip().startswith("c.A3 = 0x00000120u;"))
    branch(address, "\n".join(lines[prefix-2:prefix+1]), "SpotlightMode(c, m, dither: false)", "NativeSpotVertices")
    branch(address, "        L800C5894: ;", "SpotlightMode(c, m, dither: true)", "NativeSpotDone")
    start, end = function_span(lines, address, "nfs4")
    epilogue = next(line for line in lines[start:end+1] if line.strip().startswith("c.RA = mem.ReadU32((c.SP + 0x24u));"))
    log.append(edit(lines, address, epilogue,
                    "#if NFS4_DESKTOP_RENDERER\n        NativeSpotDone: ;\n#else\n#endif\n" + epilogue, 1))


def native_menu_shapes(lines, log):
    # Preserve the frontend's layout, gradients and texture-page splitting.
    # Lower the output stores to fields of four native vertices and a material.
    specs = (
        (0x8004E74C, "DesktopDrawShape", "S0", "c.A2 = 0x1F800000u;",
         "c.V0 = mem.ReadU32(c.T5);", [], "L8004EAE8: ;", "c.T6"),
        (0x8004EC64, "DesktopScaleShape", "S3", "c.T0 = 0x1F800000u;",
         "c.V0 = mem.ReadU32(c.A0);", [
             "c.A0 = mem.ReadU32((c.SP + 0x58u));",
             "c.S0 = mem.ReadU32((c.SP + 0x5Cu));",
             "c.S2 = mem.ReadU16((c.S4 + 0x10u));",
             "c.S1 = mem.ReadU16((c.S4 + 0x12u));",
             "mem.WriteU16((c.SP + 0x10u), mem.ReadU8(c.S4 + 0x8u));",
         ], "c.RA = mem.ReadU32((c.SP + 0x3Cu));", "c.S7"),
    )
    helpers = []
    for address, name, packet, first, last, restore, flush, flags in specs:
        start, end = function_span(lines, address, "front")
        body = lines[start+1:end+1]
        body = [line for line in body if not line.strip().startswith(("#if", "#else", "#endif"))
                and f"{name}(c, m); return;" not in line]
        begin = next(i for i, line in enumerate(body) if line.strip().startswith(first))
        stop = next(i for i in range(begin, len(body)) if body[i].strip().startswith(last))
        if restore:
            restore = [line.strip().split("; if", 1)[0] + ";" for line in body[begin:stop]
                       if re.match(r"\s*mem.WriteU32\(\(c.SP \+ 0x[0-9A-F]+u\),", line)] + restore
        body[begin:stop] = ["        " + line for line in restore]
        fields = {0x0e: "material.Clut", 0x1a: "material.TPage"}
        for i in range(4):
            fields.update({offset + 12*i: f"vertices[{i}].{field}"
                           for offset, field in ((8, "X"), (10, "Y"), (12, "U"), (13, "V"))})
        store = re.compile(rf"(\s*)mem.WriteU(8|16|32)\(\(c.{packet} \+ 0x([0-9A-F]+)u\), (?:\((?:byte|ushort)\))?(c.\w+)\);")
        result = []
        submitted = 0
        for line in body:
            if line.strip() == "{":
                result.extend((line, "        Span<HleVertex> vertices = stackalloc HleVertex[4];",
                               "        vertices.Clear();",
                               "        var material = new PrimFlags { Textured = true, Gouraud = true };"))
                continue
            if "nfs4_nfs4.SetSemiTrans(c, m);" in line:
                result.append(f"        material.SemiTrans = ({flags} & 1) != 0;")
                continue
            if "nfs4_nfs4.SetPolyGT4(c, m);" in line:
                continue
            match = store.match(line)
            if match:
                indent, size, offset, value = match.groups()
                offset = int(offset, 16)
                if offset in (3, 7):
                    continue
                if size == "32" and offset in (4, 16, 28, 40):
                    result.append(f"{indent}Nfs4Port.NativeDrawBuilders.SetColor(ref vertices[{(offset-4)//12}], {value});")
                elif offset in fields:
                    target = fields[offset]
                    cast = "byte" if size == "8" else "short" if target.endswith((".X", ".Y")) else "ushort"
                    result.append(f"{indent}{target} = ({cast}){value};")
                else:
                    sys.exit(f"{name}: unexpected render store {line.strip()}")
                continue
            if line.strip().startswith(flush):
                if flush.startswith("L"):
                    result.append(line)
                if flush.startswith("L"):
                    result.append(f"        material.SemiTrans = ({flags} & 1) != 0;")
                # S4 holds the original ShapeInfo pointer, including the help icon table.
                result.append("        Nfs4Port.NativeDrawBuilders.MenuShape(m, vertices, material, c.S4);")
                submitted += 1
                if flush.startswith("L"):
                    continue
            result.append(line)
        if submitted != 1 or any("0x1F800000u" in line for line in result):
            sys.exit(f"{name}: generated menu layout changed")
        helpers.append(f"    public static void {name}(CpuContext c, IMemory m)\n" + "\n".join(result))
        entry = "        var mem = (PSMemory)m;"
        branch = (f"#if NFS4_DESKTOP_RENDERER\n"
                  f"        if (Nfs4Port.NativeDrawBuilders.Active) {{ {name}(c, m); return; }}\n"
                  "#else\n#endif\n")
        log.append(edit(lines, address, entry, branch + entry, 1, module="front"))
    GEN.with_name("DesktopMenuShapes.cs").write_text(
        "using RecompOne.Runtime.Context;\nusing RecompOne.Runtime.Dispatch;\n"
        "using RecompOne.Runtime.Memory;\nusing RecompOne.Runtime.Hle;\n"
        "namespace Recompiled;\npublic static partial class nfs4_front\n{\n"
        + "\n".join(helpers) + "\n}\n", encoding="utf-8")


def native_menu_clip_and_video(lines, log):
    active = "Nfs4Port.NativeDrawBuilders.Active"
    draw_area = "        nfs4_nfs4.SetDrawArea_nfs4(c, m);"
    for address in (0x80013894, 0x8001A158, 0x8001D79C, 0x8003DB20, 0x8003E83C):
        start, end = function_span(lines, address, "front")
        body = lines[start:end+1]
        if any("NativeDrawBuilders.MenuClip" in line for line in body):
            continue
        calls = [i for i, line in enumerate(body) if line == draw_area]
        if len(calls) != 2:
            sys.exit(f"0x{address:08X}: expected two clip commands")
        for call in reversed(calls):
            writes = [i for i in range(call - 13, call)
                      if re.match(r"        mem\.WriteU32\(c\.\w+, c\.\w+\);", body[i])]
            if len(writes) != 3:
                sys.exit(f"0x{address:08X}: clip allocator changed")
            body[call:call+1] = [
                "#if NFS4_DESKTOP_RENDERER",
                f"        if ({active}) Nfs4Port.NativeDrawBuilders.MenuClip(c, m);",
                "        else", "#else", "#endif", draw_area,
            ]
            for i in reversed(writes):
                body[i:i+1] = ["#if NFS4_DESKTOP_RENDERER", f"        if (!{active})", "#else", "#endif", body[i]]
        lines[start:end+1] = body
        log.append(f"0x{address:08X}: direct menu clip")

    address = 0x800419E0
    start, end = function_span(lines, address, "front")
    test = next(i for i in range(start, end) if "goto L80041E54;" in lines[i])
    marker = "\n".join(lines[test:test+4])
    log.append(edit(lines, address, marker, marker + "\n#if NFS4_DESKTOP_RENDERER\n"
                    f"        if ({active})\n        {{\n"
                    "            Nfs4Port.NativeDrawBuilders.TrackVideo(c, m);\n"
                    "            goto L80041E54;\n        }\n#else\n#endif", 1, module="front"))


def native_menu_slider(lines, log):
    address = 0x80024C4C
    start, end = function_span(lines, address, "front")
    body = lines[start:end+1]
    if any("NativeDrawBuilders.MenuSliderTile" in line for line in body):
        return
    active = "Nfs4Port.NativeDrawBuilders.Active"
    for tail in ("L80025190: ;", "L80024F2C: ;"):
        submit = next(i for i, line in enumerate(body) if tail in line)
        first = max(i for i in range(submit) if "c.S0 = mem.ReadU32(c.A1);" in body[i])
        last = next(i for i in range(first, submit) if "mem.WriteU16((c.S0 + 0x16u)" in body[i])
        stop = body.index("        nfs4_nfs4.SetSemiTrans(c, m);", submit)
        if sum("mem.WriteU32(" in line for line in body[first:last+1]) != 3:
            sys.exit("Slider allocation changed")
        colors = ["#if NFS4_DESKTOP_RENDERER",
                  f"        if ({active}) Nfs4Port.NativeDrawBuilders.MenuSliderTile(m, tile, c.V0);",
                  "        else", "#else", "#endif", "        {"]
        body[submit+1:stop+1] = colors + body[submit+1:stop+1] + ["        }"]
        body[first:last+1] = [
            "#if NFS4_DESKTOP_RENDERER", f"        if ({active})",
            "        {",
            "            tile = new Nfs4Port.NativeDrawBuilders.SliderTile((short)c.S1, (short)c.S3,",
            "                (short)(c.S1 + c.S7), (short)(c.S3 + m.ReadU16(c.SP + 0x10)));",
            "        }",
            "        else", "#else", "#endif", "        {",
        ] + body[first:last+1] + ["        }"]
    entry = body.index("        var mem = (PSMemory)m;")
    body[entry+1:entry+1] = ["#if NFS4_DESKTOP_RENDERER",
                            "        Nfs4Port.NativeDrawBuilders.SliderTile tile = default;", "#else", "#endif"]
    lines[start:end+1] = body
    log.append(f"0x{address:08X}: direct slider tiles")


def native_menu_tv(lines, log):
    address = 0x800224AC
    start, end = function_span(lines, address, "front")
    body = lines[start+1:end+1]
    dispatch = "        if (Nfs4Port.NativeDrawBuilders.Active) { DesktopDrawTV(c, m); return; }"
    if dispatch in body:
        i = body.index(dispatch)
        del body[i-1:i+3]

    # Strip each of the four FT4/GT4 allocation sequences. Preserve the tint
    # arithmetic interleaved with the two reflected variants.
    def remove_allocator(begin, end, keep=()):
        first = next(i for i, line in enumerate(body) if begin in line)
        last = next(i for i in range(first+1, len(body)) if end in body[i])
        old = body[first:last+1]
        result = [line for line in old if any(marker in line for marker in keep)]
        if len(result) != len(keep) or sum("mem.WriteU32" in line for line in old) != 3:
            sys.exit(f"Unexpected TV allocation at {begin}")
        body[first:last+1] = result

    remove_allocator("c.S7 = c.S7 | 0x0004u;", "mem.WriteU32(c.A1, c.V0);")
    remove_allocator("c.S0 = mem.ReadU32(c.S7);", "mem.WriteU32(c.A0, c.V0);",
                     ("c.T4 = mem.ReadU32((c.SP + 0x24u));", "c.T1 = _s - _t;", "(long)(int)_s * (int)_t;"))
    remove_allocator("c.S4 = c.S4 | 0x0004u;", "mem.WriteU32(c.A1, c.V0);")
    remove_allocator("c.A0 = mem.ReadU32(c.S7);", "mem.WriteU32(c.A0, c.V0);",
                     ("c.T0 = c.LO;", "(long)(int)_s * (int)_t;"))

    ranges = (
        ("c.V0 = (uint)((int)c.S5 >> 17);", "mem.WriteU16((c.S0 + 0xEu), (ushort)c.V0);", False, True),
        ("c.A1 = c.LO;", "mem.WriteU16((c.S0 + 0xEu), (ushort)c.V0);", True, True),
        ("mem.WriteU32((c.S0 + 0x4u), c.FP);", "mem.WriteU16((c.S0 + 0xEu), (ushort)c.V0);", False, False),
        ("c.V0 = 0x0000000Cu;", "mem.WriteU16((c.S0 + 0xEu), (ushort)c.V0);", True, False),
    )
    store = re.compile(r"\s*mem.WriteU(8|16|32)\(\(c.S0 \+ 0x([0-9A-F]+)u\), (?:\((?:byte|ushort)\))?(c.\w+)\);")
    first = 0
    for begin, end, gouraud, transparent in ranges:
        first = next(i for i in range(first, len(body)) if begin in body[i])
        last = next(i for i in range(first, len(body)) if end in body[i])
        fields = {0x0e: "material.Clut", (0x1a if gouraud else 0x16): "material.TPage"}
        color_offsets = {4 + 12*i: i for i in range(4)} if gouraud else {4: None}
        for i in range(4):
            stride = 12 if gouraud else 8
            fields.update({offset + stride*i: f"vertices[{i}].{field}"
                           for offset, field in ((8, "X"), (10, "Y"), (12, "U"), (13, "V"))})
        replacement = ["        vertices.Clear();", "        material = new PrimFlags { Textured = true, "
                       f"Gouraud = {str(gouraud).lower()}, SemiTrans = {str(transparent).lower()} }};"]
        stores = 0
        for line in body[first:last+1]:
            match = store.match(line)
            if match:
                size, offset, value = match.groups()
                offset = int(offset, 16)
                stores += 1
                if offset in (3, 7):
                    continue
                if size == "32" and offset in color_offsets:
                    idx = color_offsets[offset]
                    indices = range(4) if idx is None else (idx,)
                    replacement.extend(f"        Nfs4Port.NativeDrawBuilders.SetColor(ref vertices[{i}], {value});"
                                       for i in indices)
                elif offset in fields:
                    target = fields[offset]
                    cast = "byte" if size == "8" else "short" if target.endswith((".X", ".Y")) else "ushort"
                    replacement.append(f"        {target} = ({cast}){value};")
                else:
                    sys.exit(f"Unexpected TV draw field {line.strip()}")
            elif "nfs4_nfs4.SetShadeTex(c, m);" in line:
                replacement.append("        material.RawTexture = c.A1 != 0;")
            elif "nfs4_nfs4.SetPolyFT4(c, m);" not in line and "nfs4_nfs4.SetSemiTrans(c, m);" not in line:
                replacement.append(line)
        if stores != (24 if gouraud else 19):
            sys.exit(f"Unexpected number of TV fields at {begin}: {stores}")
        replacement.append("        Nfs4Port.NativeDrawBuilders.MenuShape(m, vertices, material);")
        body[first:last+1] = replacement
        first += len(replacement)

    if any(re.search(r"mem.(?:Read|Write)U\d+\(\(?c.S0(?: \+|\))", line) for line in body):
        sys.exit("TV draw still references the packet register")
    body[1:1] = ["        Span<HleVertex> vertices = stackalloc HleVertex[4];", "        PrimFlags material;"]
    GEN.with_name("DesktopMenuTv.cs").write_text(
        "using RecompOne.Runtime.Context;\nusing RecompOne.Runtime.Memory;\nusing RecompOne.Runtime.Hle;\n"
        "namespace Recompiled;\npublic static partial class nfs4_front\n{\n"
        "    private static void DesktopDrawTV(CpuContext c, IMemory m)\n" + "\n".join(body) + "\n}\n",
        encoding="utf-8")
    entry = "        var mem = (PSMemory)m;"
    log.append(edit(lines, address, entry, "#if NFS4_DESKTOP_RENDERER\n" + dispatch + "\n#else\n#endif\n" + entry,
                    1, module="front"))

    address = 0x80022158
    start, end = function_span(lines, address, "front")
    body = lines[start:end+1]
    if not any("NativeDrawBuilders.TvBar" in line for line in body):
        entries = [i for i, line in enumerate(body) if "c.A3 = c.A3 | 0x0004u;" in line]
        if len(entries) != 2:
            sys.exit("TV scan-line geometry changed")
        for i, height, label in reversed(list(zip(entries, ("(short)c.T2", "1"), ("L80022304", "L800223E8")))):
            body[i:i] = ["#if NFS4_DESKTOP_RENDERER", "        if (Nfs4Port.NativeDrawBuilders.Active)", "        {",
                         f"            Nfs4Port.NativeDrawBuilders.TvBar(c, m, {height});",
                         f"            goto {label};", "        }", "#else", "#endif"]
        lines[start:end+1] = body
    log.append(f"0x{address:08X}: direct TV scan lines")


def menu_resources(lines, log):
    hook = "        L800F5C9C: ;"
    log.append(edit(lines, 0x800F5C14, hook,
                    "#if NFS4_DESKTOP_RENDERER\n"
                    "        Nfs4Port.MenuResource.Decode(c, mem);\n#endif\n" + hook, 1))
    prepare_menu_loop(lines, 0x800F7D8C, "nfs4")


def prepare_menu_loop(lines, address, module):
    # Compile the long-running front-end loop and the first preview video
    # decoder at their final tier in DesktopWarmup. Switching tiers inside
    # these loops otherwise stalls the game thread for several refreshes.
    start, _ = function_span(lines, address, module)
    attr = "    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]"
    fast = attr[:-2] + " | System.Runtime.CompilerServices.MethodImplOptions.AggressiveOptimization)]"
    marker = ["#if NFS4_DESKTOP_RENDERER", fast, "#else", attr, "#endif"]
    if lines[start - len(marker):start] != marker:
        if lines[start - 1] != attr:
            raise ValueError(f"Changed loop signature at {address:08X}")
        lines[start - 1:start] = marker


def menu_load_polls(lines, module, log):
    # Only synchronous resource waits. Video playback, audio callbacks and
    # the ordinary frame loop retain their original clock.
    sites = {
        "nfs4": ((0x800ECB18, "800ECB9C"), (0x800FDAF0, "800FDB34")),
        "front": ((0x800260CC, "8002612C"), (0x800511B0, "80051218"),
                  (0x8003895C, "80038AEC"), (0x80040CF0, "80040D10")),
    }
    poll = "        RecompOne.Runtime.Interrupts.Poll(c, m);"
    for address, label in sites[module]:
        begin = f"        L{label}: ;\n"
        replacement = (begin + "#if NFS4_DESKTOP_RENDERER\n" +
                       poll.replace("Interrupts.Poll(", "Interrupts.PollMenuLoad(") +
                       "\n#else\n" + poll + "\n#endif")
        log.append(edit(lines, address, begin + poll, replacement, 1, module=module))


def main():
    lines = GEN.read_text(encoding="utf-8").split("\n")
    log = []
    desktop_parity_hooks(lines, log)
    menu_load_polls(lines, "nfs4", log)
    menu_resources(lines, log)
    # An audio interrupt may arrive during teardown of the track preview.
    # Check the channel link before the callback dereferences its slot byte.
    entry = "        var mem = (PSMemory)m;"
    log.append(edit(lines, 0x800E96EC, entry, entry + "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (!Nfs4Port.StreamAudio.CanRelease(mem, c.A0)) return;\n#endif", 1))
    # Keep the original vertical FOV, then adapt horizontal coverage to the viewport.
    hook = "        c.RA = 0x80085D0Cu;"
    log.append(edit(lines, 0x80085A2C, hook, "        Nfs4Port.Enhancements.FitCamera(m, c.S3);\n" + hook, 1))
    hook = "RecompOne.Runtime.Pgxp.PgxpCpu.Sh(2, (c.V1 + 0x2u), c.V0);"
    log.append(edit(lines, 0x800D1798, hook,
                    hook + "\n        Nfs4Port.Enhancements.StoreSkyVertex(m, c.V1);", 1))
    for addr, action, desktop in ((0x800B4078, "BeginRaceFrame", "BeginFrame"), (0x800B44F0, "EndRace", "EndRace")):
        hook = "        var mem = (PSMemory)m;"
        log.append(edit(lines, addr, hook, hook + f"\n        RecompOne.Runtime.Hle.Display.{action}();"
                        f"\n#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.DesktopRace.{desktop}();\n#else\n#endif", 1))
    hook = "        L800D2268: ;"
    # Capture before the first loop's label, so backward branches do not capture overwritten coordinates.
    log.append(edit(lines, 0x800D207C, hook.strip(), "Nfs4Port.Enhancements.CaptureHorizon(m, m.ReadU32(c.GP + 0x133Cu), c.SP);\n" + hook.strip(), 1))
    hook = "        c.RA = 0x800D232Cu;"
    log.append(edit(lines, 0x800D207C, hook, "        Nfs4Port.Enhancements.StoreHorizon(m);\n" + hook, 1))
    log.append(edit(lines, 0x800D207C, "nfs4_nfs4.Horizon_InterpolateLineSCoords__FP7DVECTORN20Piii(c, m);",
                    "Nfs4Port.Enhancements.InterpolateHorizon(c, m);", 3))
    for addr in (0x800CFF30, 0x800D021C):
        hook = "RecompOne.Runtime.Pgxp.PgxpCpu.Sh(2, (c.SP + 0x32u), c.V0);"
        log.append(edit(lines, addr, hook, hook + "\n        Nfs4Port.Enhancements.StoreSkyVertex(m, c.SP + 0x30u);",
                        2 if addr == 0x800CFF30 else 1))
    # The sun also uses its screen Y to position the glow and lens reflections.
    hook = "L800CFFEC: ;"
    log.append(edit(lines, 0x800CFF30, hook, hook + "\n        c.V0 = (uint)(short)mem.ReadU16(c.SP + 0x32u);", 1))
    # Stars use the same dome coordinates and cull with the Y still in V1.
    hook = "RecompOne.Runtime.Pgxp.PgxpCpu.Sh(3, (c.SP + 0x22u), c.V1);"
    log.append(edit(lines, 0x800D1EC0, hook, hook +
                    "\n        Nfs4Port.Enhancements.StoreSkyVertex(m, c.SP + 0x20u);" +
                    "\n        c.V1 = (uint)(short)mem.ReadU16(c.SP + 0x22u);", 1))
    hook = "RecompOne.Runtime.Pgxp.PgxpCpu.Sh(2, (c.SP + 0x1Au), c.V0);"
    log.append(edit(lines, 0x800CF8CC, hook, hook + "\n        Nfs4Port.Enhancements.PlaceLensPiece(m, c.SP + 0x18u, m.ReadU32(c.SP + 0xB8u), m.ReadU32(c.T0));", 1))
    hook = "        var mem = (PSMemory)m;"
    log.append(edit(lines, 0x800CF458, hook, hook + "\n        uint flareOrigin = c.A0;", 1))
    hook = "        c.RA = 0x800CF4ECu;"
    log.append(edit(lines, 0x800CF458, hook, "        Nfs4Port.Enhancements.PlaceFlareCorners(m, c.A0, flareOrigin);\n" + hook, 1))
    # Halo2 adds random() % 20 to all six color channels and four times that
    # amount to its radius. Keep the RNG advance and use the authored lamp values.
    hook = "nfs4_nfs4.random(c, m);"
    log.append(edit(lines, 0x800CE290, hook, hook + "\n        c.V0 = 0u;", 1))
    # The ordering tables for the world and for UI are distinct, including in split screen.
    for addr, pause in ((0x800BF0F0, "false"), (0x800DDBB0, "true")):
        log.append(edit(lines, addr, "nfs4_nfs4.DrawOTag_nfs4(c, m);",
                        f"Nfs4Port.Enhancements.DrawView(c, m, {pause});", 1))
    # The game switches coordinate units for cars, midground meshes and subdivided terrain.
    # Record each source's unit while its transform is known, before sorting GPU packets.
    entry = "        var mem = (PSMemory)m;"
    # All four producers of the DrawW mesh cache. Track and simple scenery have a
    # camera-relative origin. Transformed objects and spike belts use the GTE translation.
    for addr, reg, action in (
        (0x800C7D00, "S0", "SetMeshOrigin(m, c.S2, c.S3 + 8u, 10)"),
        (0x800C8F74, "S0", "SetMeshOrigin(m, c.S3, c.S2 + 8u, c.S5 == uint.MaxValue ? 12 : 10)"),
        (0x800C8C1C, "S2", "ClearMeshOrigin()"),
        (0x800CB280, "A0", "ClearMeshOrigin()"),
    ):
        value = "0u" if action.startswith("Clear") else "c.V0"
        hook = f"mem.WriteU16((c.{reg} + 0xF8u), (ushort){value});"
        log.append(edit(lines, addr, hook, f"Nfs4Port.TrackGeometry.{action};\n        " + hook, 1))
    log.append(edit(lines, 0x800C7288, entry, entry +
                    "\n        int corner = 0; float worldScale = Nfs4Port.TrackGeometry.WorldScale(m, c.A0);"
                    "\n        uint localXY, localZ;", 1))
    hook = "        { var _v = c.T2; c.T3 = (uint)((int)c.T2 >> 16);"
    log.append(edit(lines, 0x800C7288, hook,
                    "        localXY = c.T2; localZ = c.V0;\n" + hook, 4))
    log.append(edit(lines, 0x800C7288, "RecompOne.Runtime.Gte.Rtps(12, false);",
                    "Nfs4Port.TrackGeometry.ProjectMeshCorner(ref corner, worldScale, localXY, localZ);", 4))
    for addr, scale in ((0x800CA618, "1f"), (0x800C9DFC, "0.0625f")):
        log.append(edit(lines, addr, entry, entry + "\n        int corner = 0; float worldScale = " + scale + ";", 1))
        log.append(edit(lines, addr, "RecompOne.Runtime.Gte.Rtps(12, false);",
                        "Nfs4Port.TrackGeometry.ProjectCorner(ref corner, worldScale, 4f);", 4))
    for addr, action in ((0x800C6944, "LoadCorner(c.A0)"), (0x800C5EB4, "Midpoint(c.A0, c.A1, c.A2)"),
                         (0x800C5DB8, "PrepareFace(c, m, true)"), (0x800C5E44, "PrepareFace(c, m, false)")):
        log.append(edit(lines, addr, entry, entry + "\n        Nfs4Port.TrackGeometry." + action + ";", 1))
    for addr, count in ((0x800C0AC8, 5), (0x800C207C, 1), (0x800C22E0, 4), (0x800C47B4, 1)):
        log.append(edit(lines, addr, "RecompOne.Runtime.Gte.Rtpt(12, false);",
                        "RecompOne.Runtime.Gte.Rtpt(12, false, 0.25f);", count))
    for draw in ("func_800C22E0", "func_800C47B4", "DrawC_Prim__FP10matrixtdefP8coorddefP16Transformer_zObjP20Transformer_zOverlayiP13Draw_CarCache"):
        log.append(edit(lines, 0x800B2E30, f"nfs4_nfs4.{draw}(c, m);",
                        f"Nfs4Port.TrackGeometry.DrawCarPart(c, m, nfs4_nfs4.{draw});", 1))
    for addr, label, packet in ((0x800C0AC8, "L800C0F44", "A1"), (0x800C22E0, "L800C29AC", "A3")):
        hook = "        " + label + ": ;"
        log.append(edit(lines, addr, hook, hook + "\n        Nfs4Port.TrackGeometry.LicensePlate(m, c." + packet + ");", 1))
    # The race loader owns four texture passes, separate from the showroom.
    log.append(edit(lines, 0x800AFBC4, "nfs4_nfs4.CarIO_ReadInCarTextureData__FPcP8Car_tObjii(c, m);",
                    "Nfs4Port.CarMaterials.LoadRaceTexture(c, m);", 4))
    for addr in (0x800BD4EC, 0x800BDC98):
        log.append(edit(lines, addr, entry, entry + "\n        Nfs4Port.CarMaterials.BackHeadlamps(m, c.A0, c.A1);", 1))
    # Both dashboard name tables have 29 entries. The first traffic car must use
    # the same generic dashboard as the rest, for either player and time of day.
    for reg, index in (("A0", 4), ("A1", 5)):
        old = (f"(int)c.{reg} < 30 ? 1u : 0u; if (RecompOne.Runtime.Pgxp.Pgxp.CpuTracking) "
               f"RecompOne.Runtime.Pgxp.PgxpCpu.Slti(2, {index}, 30, c.V0, _v);")
        log.append(edit(lines, 0x80092FCC, old, old.replace("30", "29"), 2))
    # disable sub-divide correction (PGXP textures fix) (0x800C6A04..) only while PGXP is on
    log.append(edit(lines, 0x800C6970, "(int)c.V0 < 320 ?",
                    "(int)c.V0 < (RecompOne.Runtime.Pgxp.Pgxp.Enabled ? 1344 : 320) ?", 4))
    
    desktop_driving(lines, log)
    # Sample steering with the other local controls, so the queue, recorder and network
    # player all see the same value. The two stores are the normal and modifier layouts.
    hook = "        mem.WriteU8(c.T3, (byte)c.V0);"
    log.append(edit(lines, 0x8009CF3C, hook, "        c.V0 = Nfs4Port.Driving.Steering(c.V0, c.FP);\n" + hook, 2))
    # The game's analog device can also map RX/RY to pedals and LX to steering.
    # Supply neutral for those three legacy axes during races; retain menu bindings.
    hook = "c.V1 = mem.ReadU8(c.V0);"
    log.append(edit(lines, 0x800BE7A0, hook,
                    "c.V1 = RecompOne.Runtime.Hle.Display.RaceActive && c.A0 < 3u ? 128u : mem.ReadU8(c.V0);", 1))
    hook = "RecompOne.Runtime.Pgxp.PgxpCpu.Sw(10, (c.S3 + 0x8u), c.T2);"
    log.append(edit(lines, 0x80085A2C, hook, hook + "\n        Nfs4Port.Driving.Orbit(m, c.S1, c.S0, c.S3);", 1))
    hook = "        c.V0 = mem.ReadU32((c.V0 + 0x44D0u));"
    log.append(edit(lines, 0x80085A2C, hook, "        Nfs4Port.Driving.LookFromCar(m, c.S1, c.S2, c.S3);\n" + hook, 1))
    # Contexts store squared horizontal distances for chunks, props, mesh LOD and lines.
    for offset, reg, count in ((0x8C, "V0", 1), (0x8C, "V1", 1), (0x90, "V0", 2),
                               (0x94, "V0", 1), (0x98, "V0", 2)):
        old = f"mem.WriteU32((c.A0 + 0x{offset:X}u), c.{reg});"
        log.append(edit(lines, 0x8007EEA8, old, f"c.{reg} *= 4u; " + old, count))
    # Subdivision bias depends on the material. Halve the physical depth before adding the bias.
    hook = "        c.V0 = (uint)(short)mem.ReadU16((c.A0 + 0x148u));"
    log.append(edit(lines, 0x800C5F8C, hook, "        c.A1 = (uint)(((int)c.A1 + 1) >> 1);\n" + hook, 1))
    # Cars use linear 16.16 depths. The far test includes a three-unit near margin.
    for reg, value, count in (("S0", "000C0000", 2), ("S4", "003C0000", 1),
                              ("S0", "00240000", 1), ("S4", "00780000", 1)):
        old = f"c.{reg} = 0x{value}u;"
        log.append(edit(lines, 0x800B03E4, old, f"c.{reg} = 2u * 0x{value}u;", count))
    log.append(edit(lines, 0x800B03E4, "c.V0 = 0x00CB0000u;", "c.V0 = 0x01930000u;", 1))
    # The map caption, CD panel, wingman panel and speed digits use transient packet memory.
    # Record their ranges while the game knows which complete widget it is building.
    entry = "        var mem = (PSMemory)m;"
    log.append(edit(lines, 0x800D8EA4, entry, entry + "\n        Nfs4Port.RaceHud.BeginHud();", 1))
    for call, side in (("Hud_BuildCdPlayer__Fii", "-1"), ("Hud_BuildWingmanInterface__Fi", "1"),
                       ("func_800D5A44", "m.ReadU32(0x8011486c) > 1 ? 1 : 0")):
        hook = f"nfs4_nfs4.{call}(c, m);"
        start = f"\n#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.RaceHud.SetNativeAnchor({side});\n#else\n#endif\n        "
        log.append(edit(lines, 0x800D8EA4, hook, start + "Nfs4Port.RaceHud.BeginGroup(m);\n        " + hook +
                        "\n        Nfs4Port.RaceHud.EndGroup(m, " + side + ");", 1))
    hook = "nfs4_nfs4.Hud_NextPlayerNameOrCarOrTime__Fi(c, m);"
    log.append(edit(lines, 0x800D8EA4, hook, "\n#if NFS4_DESKTOP_RENDERER\n        Nfs4Port.RaceHud.SetNativeAnchor(1);\n#else\n#endif\n        "
                    "Nfs4Port.RaceHud.BeginGroup(m);\n        " + hook, 1))
    hook = "nfs4_nfs4.Hud_FBuildF4__FiiiiiUlcc(c, m);\n        L800D961C: ;"
    log.append(edit(lines, 0x800D8EA4, hook, hook.replace("\n", "\n        Nfs4Port.RaceHud.EndGroup(m, 1);\n"), 1))
    desktop_race_hooks(lines, log)
    native_draw_builders(lines, log, "nfs4", (
        (0x800CC00C, "FontGlyph(c, m)"),
        (0x800D2ACC, "HudTexturePage(c, m)"),
        (0x800D2C44, "HudSprite(c, m)"),
        (0x800D343C, "HudShape(c, m, shaded: true)"),
        (0x800D34C8, "HudShape(c, m, shaded: false)"),
        (0x800D3558, "HudPanel(c, m)"),
        (0x800CF180, "FlareSolidQuad(c, m)"),
        (0x800CF37C, "FlareQuad(c, m)"),
    ))
    native_hud_speed(lines, log)
    native_hud_views(lines, log)
    native_hud_elements(lines, log)
    controller_preferences(lines, log, "nfs4")
    native_effects(lines, log)
    hook = "        L800C4434: ;"
    log.append(edit(lines, 0x800C4034, hook, hook +
                    "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativePreview.TryDrawFace(c, m)) goto L800C42D4;\n"
                    "#else\n#endif", 1))
    def preview_branch(address, old, desktop, expected=1):
        log.append(edit(lines, address, old, "#if NFS4_DESKTOP_RENDERER\n" + desktop +
                        "\n#else\n" + old + "\n#endif", expected))
    preview_branch(0x800BFAC8, next(
        line for line in lines if "c.RA = 0x800BFC38u; if " in line) +
        "\n        nfs4_nfs4.ClearOTagR_nfs4(c, m);",
        "        c.RA = 0x800BFC38u;\n"
        "        if (Nfs4Port.NativePreview.Capturing || Nfs4Port.DesktopRace.CapturingCarEffects)\n"
        "        {\n"
        "            RecompOne.Runtime.Sdk.LibGpu.PrepareNativeSubpass(c.A0, c.A1);\n"
        "            ((PSMemory)m).DrawAudit?.WatchOrder(c.A0, c.A1);\n"
        "        }\n"
        "        else nfs4_nfs4.ClearOTagR_nfs4(c, m);")
    preview_branch(0x800BFAC8, "        nfs4_nfs4.SetDrawMode_nfs4(c, m);",
                   "        if (Nfs4Port.NativePreview.Capturing || Nfs4Port.DesktopRace.CapturingCarEffects)\n"
                   "            Nfs4Port.NativePreview.KeepMaterialState(c, m);\n"
                   "        else nfs4_nfs4.SetDrawMode_nfs4(c, m);", 4)
    hook = "        L800C0A64: ;"
    log.append(edit(lines, 0x800C0A08, hook, hook +
                    "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativePreview.Capturing || Nfs4Port.DesktopRace.CapturingCarEffects)\n        {\n"
                    "            Nfs4Port.NativePreview.SubmitGroup(c, m);\n            goto L800C0AC0;\n        }\n"
                    "#else\n#endif", 1))
    native_draw_clear(lines, log, "nfs4", (0x800EE564,))
    call = "        nfs4_nfs4.ClearOTagR_nfs4(c, m);"
    log.append(edit(lines, 0x800F1328, call, "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (!Nfs4Port.NativeDrawBuilders.Active)\n#else\n#endif\n" + call, 1))
    hook = "        L800CFE90: ;"
    log.append(edit(lines, 0x800CF8CC, hook, hook +
                    "\n#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.NativeDrawBuilders.Active)\n"
                    "        {\n"
                    "            Nfs4Port.NativeDrawBuilders.FlareBlend(m);\n"
                    "            goto L800CFF00;\n"
                    "        }\n#else\n#endif", 1))
    # -I excludes the script directory from Python's default search path.
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
    try:
        import desktop_simulation, lan_hooks
    finally:
        sys.path.pop(0)
    # On a repeated run keep LAN calls outside the simulation prologues,
    # exactly where they are inserted after a clean recompilation.
    source = "\n".join(lines)
    if "Nfs4Port.Lan." in source:
        source = lan_hooks.apply(source, remove=True)
    source = lan_hooks.race_tables(source)
    simulation = desktop_simulation.generate(source, GEN.with_name("DesktopSimulation.cs"), log)
    GEN.write_text(lan_hooks.apply(simulation), encoding="utf-8")
    front = GEN.with_name("front.cs")
    lines = front.read_text(encoding="utf-8").split("\n")
    controller_preferences(lines, log, "front")
    menu_load_polls(lines, "front", log)
    prepare_menu_loop(lines, 0x800143C8, "front")
    # A menu frame may contain a live model and its reflection among ordinary UI tiles.
    # Keep this tag until the frontend has submitted the complete ordering table.
    hook = "        var mem = (PSMemory)m;"
    log.append(edit(lines, 0x80012BA8, hook, hook + "\n        RecompOne.Runtime.Hle.Display.MenuModelFrame = true;", 1, module="front"))
    hook = "nfs4_nfs4.Draw_StopFrameRender__Fv(c, m);"
    log.append(edit(lines, 0x80013894, hook, hook + "\n        RecompOne.Runtime.Hle.Display.MenuModelFrame = false;", 1, module="front"))
    # Preserve the main screen's authored window layouts and staggered tile order.
    entry = "        var mem = (PSMemory)m;"
    for addr, handle in ((0x80037624, "m.ReadU32(c.A0 + 0x64u)"), (0x80038CD0, "0u")):
        log.append(edit(lines, addr, entry, entry + "\n        Nfs4Port.MainMenuWall.BeginMovie(" + handle + ");", 1, module="front"))
    hook = "mem.WriteU8((c.S0 + 0x3C5u), (byte)c.V0);"
    log.append(edit(lines, 0x80037624, hook, hook + "\n        Nfs4Port.MainMenuWall.SetMovieRegion(m, c.S0 + 0x3C2u, (int)c.S2, (int)c.S3, m.ReadU8(c.S1 + 2), m.ReadU8(c.S1 + 3));", 1, module="front"))
    hook = "nfs4_front.videodecode__FP11VIDEOSTRUCTP14STREAMCHUNKHDRii(c, m);"
    log.append(edit(lines, 0x80051528, hook, hook + "\n        if (c.V0 != 0) Nfs4Port.MainMenuWall.FrameDecoded(c.S0, c.S5);", 1, module="front"))
    log.append(edit(lines, 0x80037BB8, "nfs4_front.DrawTV__FR9tTVConfig(c, m);",
                    "Nfs4Port.MainMenuWall.DrawTile(c, m);", 1, module="front"))
    # FE audio init opens the selected language bank at 800519F8. Speech
    # segments use absolute offsets into that same bank. Reopening it in
    # the desktop CD scheduler blocks the menu behind outstanding reads.
    # Keep the original open for initialisation, failure and other paths.
    hook = "        nfs4_nfs4.setasyncfile(c, m);"
    log.append(edit(lines, 0x80015E5C, hook,
                    "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (c.A0 != 0x800519F8u || mem.ReadU32(c.GP + 0x197Cu) == 0u)\n"
                    "        {\n            nfs4_nfs4.setasyncfile(c, m);\n        }\n"
                    "#else\n" + hook + "\n#endif", 1, module="front"))
    # The original front end advances the automatic turntable 3 units per
    # two NTSC fields. Do not change steering, free-look or menu input rates.
    old = ("{ var _v = c.V0; c.V0 = c.V0 + 0x3u; if (RecompOne.Runtime.Pgxp.Pgxp.CpuTracking) "
           "RecompOne.Runtime.Pgxp.PgxpCpu.Addi(2, 2, 3, c.V0, _v); }")
    new = ("c.V0 = Nfs4Port.MainMenuWall.NextAngle(c.V0); "
           "if (RecompOne.Runtime.Pgxp.Pgxp.CpuTracking) RecompOne.Runtime.Pgxp.PgxpCpu.Invalidate(2);")
    for addr in (0x8003CAE4, 0x8003DB20, 0x8003E83C):
        log.append(edit(lines, addr, old, new, 1, module="front"))
    # Menu queries only. The progress arrays and save serialization retain their original values.
    for addr, reg, load in ((0x80016374, "V0", "mem.ReadU8((c.V0 + 0x208u))"),
                            (0x80016FD8, "V1", "mem.ReadU8((c.V0 + 0x208u))"),
                            (0x80016FD8, "V0", "mem.ReadU8((c.V0 + 0x238u))"),
                            (0x80018214, "V0", "mem.ReadU8((c.V0 + 0x238u))"),
                            (0x80021C04, "V0", "mem.ReadU8((c.S0 + 0x8u))"),
                            (0x800220B0, "A1", "mem.ReadU32((c.A0 + 0x8u))")):
        log.append(edit(lines, addr, f"c.{reg} = {load};",
                        f"c.{reg} = Nfs4Port.HighStakesSettings.UnlockAll ? 1u : {load};", 1, module="front"))
    # In Pursuit the menu separately checks the regional police-car unlock.
    hook = "        nfs4_front.FECheat_IsCheatEnabled__F10tCheatCode(c, m);"
    log.append(edit(lines, 0x80018214, hook, hook + "\n        if (Nfs4Port.HighStakesSettings.UnlockAll) c.V0 = 1u;", 1, module="front"))
    native_draw_builders(lines, log, "front", (
        (0x8001C25C, "MenuSubtractiveBox(c, m)"),
        (0x800379FC, "MenuDropShadow(c, m)"),
        (0x8004672C, "MemoryCardIcon(c, m)"),
        (0x8004C2E0, "MenuRectEdges(c, m)"),
        (0x8004DBC0, "MenuBlend(c, m)"),
        (0x8004F12C, "MenuQuad(c, m, shaded: false, transparent: false)"),
        (0x8004F1C4, "MenuQuad(c, m, shaded: true, transparent: false)"),
        (0x8004F2B4, "MenuQuad(c, m, shaded: true, transparent: true)"),
        (0x8004F3B8, "MenuQuad(c, m, shaded: false, transparent: true)"),
        (0x8004F49C, "ReflectedFontGlyph(c, m)"),
    ))
    # Offer the host-only gamepad preset without adding an invalid fourth
    # entry to the original configuration table or its memory-card record.
    for addr, forward in ((0x80024060, "true"), (0x800240C8, "false")):
        entry = "        var mem = (PSMemory)m;"
        log.append(edit(lines, addr, entry, "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (Nfs4Port.HighStakesSettings.StepDrivingPreset(m, c.A0, {forward})) return;\n"
                        "#endif\n" + entry, 1, module="front"))
    anchor = "        c.RA = 0x8001F300u;"
    log.append(edit(lines, 0x8001F1E4, anchor, "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.ButtonPrompts.DrivingGuide && mem.ReadU32(c.S4 + 4) == 522)\n"
                    "        {\n            c.A0 = c.SP + 0x18u;\n            mem.WriteU16(c.A0, 'M');\n        }\n"
                    "#endif\n" + anchor, 1, module="front"))
    for register in ("A0", "A3"):
        load = f"        c.{register} = mem.ReadU8((c.S3 + 0x6Du));"
        log.append(edit(lines, 0x8004544C, load, "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (Nfs4Port.ButtonPrompts.DrivingGuide) c.{register} = 0;\n"
                        "        else\n#endif\n" + load, 1, module="front"))
    anchor = "        c.RA = 0x800456E8u;"
    log.append(edit(lines, 0x8004544C, anchor, "#if NFS4_DESKTOP_RENDERER\n"
                    "        Nfs4Port.ButtonPrompts.GuideCaption(m, c.SP + 0x20u, c.S3, c.S5);\n"
                    "#endif\n" + anchor, 1, module="front"))
    anchor = "        c.RA = 0x80045930u;"
    log.append(edit(lines, 0x8004544C, anchor, "#if NFS4_DESKTOP_RENDERER\n"
                    "        Nfs4Port.ButtonPrompts.CaptionEnd(c.A1, c.A3);\n"
                    "#endif\n" + anchor, 1, module="front"))
    color = "        c.FP = mem.ReadU32(c.V0);"
    log.append(edit(lines, 0x8004544C, color, "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (Nfs4Port.ButtonPrompts.ModernGuide(m, c.S3)) c.FP = 0xffe6cfu;\n"
                    "        else\n#endif\n" + color, 1, module="front"))
    # Keep the input, vibration and menu state machine intact. Replace
    # only its visual layers and the lines on the configuration diagram.
    entry = "        var mem = (PSMemory)m;"
    for addr, draw in ((0x80043F64, "ControllerDiagram"), (0x80045128, "ControllerKey")):
        log.append(edit(lines, addr, entry, "#if NFS4_DESKTOP_RENDERER\n"
                        f"        if (Nfs4Port.NativeDrawBuilders.{draw}(c, m)) return;\n"
                        "#endif\n" + entry, 1, module="front"))
    shape = "        nfs4_front.DrawShapeExtended__FiiiiiiP18tDrawShapeExtended(c, m);"
    log.append(edit(lines, 0x8001CC64, shape, "#if NFS4_DESKTOP_RENDERER\n"
                    "        if (!Nfs4Port.NativeDrawBuilders.ControllerHeader(c, m))\n"
                    "#endif\n" + shape, 1, module="front"))
    for effect in (shape, "        nfs4_nfs4.Flare_2DHalo__Fiiiii(c, m);"):
        log.append(edit(lines, 0x800441CC, effect, "#if NFS4_DESKTOP_RENDERER\n"
                        "        if (!RecompOne.Runtime.Hle.GlCore.ModernInterface)\n"
                        "#endif\n" + effect, 1, module="front"))
    native_menu_shapes(lines, log)
    call = "        nfs4_nfs4.R3DCar_InsertCarFacetMenuII__FP8Car_tObji(c, m);"
    log.append(edit(lines, 0x80012BA8, call, "#if NFS4_DESKTOP_RENDERER\n"
                    "        Nfs4Port.NativePreview.Render(c, m);\n#else\n" + call + "\n#endif", 2, module="front"))
    native_menu_tv(lines, log)
    native_menu_clip_and_video(lines, log)
    native_menu_slider(lines, log)
    front.write_text(lan_hooks.apply_front("\n".join(lines)), encoding="utf-8")
    main_overlay = GEN.with_name("main.cs")
    lines = main_overlay.read_text(encoding="utf-8").split("\n")
    native_draw_clear(lines, log, "main", (0x801D1CD0, 0x801D1D98))
    main_overlay.write_text("\n".join(lines), encoding="utf-8")
    print("\n".join(log))


if __name__ == "__main__":
    main()
