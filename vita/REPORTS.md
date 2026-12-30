# Reporting a graphics issue on PS Vita

Direct GXM builds can capture a frame and your notes on the console. You can do this offline without a PC. Reporting starts disabled each time you open the game.

## Capture and save

1. Hold both upper corners of the front touchscreen for about a second, then release. A green debug badge and a short hint appear in the upper right. Repeat the gesture to disable reporting.
2. Hold **R**, press **D-pad Down**, then release both. The game captures the frame before opening the keyboard and pauses scene processing while you type.
3. Describe the issue. Hide the keyboard or press Enter to review the draft. Release any held buttons before choosing your next action.
4. Use the controls below or tap the matching labels on the review screen.

| Button | Action |
| --- | --- |
| Cross | Save the screenshot and notes. |
| Triangle | Edit the description. |
| Square | Add or edit steps to reproduce the issue. |
| Circle twice | Discard the draft. |

A green confirmation shows the capture time once both files are saved. If saving fails, retry from the review screen. Hiding the keyboard keeps the draft in memory. Closing the game discards any unsaved draft.

Each field accepts up to 500 UTF-16 code units. The preview uses uppercase letters. The saved files preserve the original case. For flicker, take a second capture and describe what changed and where. Each report holds one frame.

## Review saved reports

Press **R + D-pad Right** to open or close the list. The game pauses while it is open. Release the direction before pressing it again. Use Up and Down to select a report, Cross to toggle the full screenshot and Circle to go back one step.

The list shows the date, time, scene type and start of the description. A green bar marks the most recent save in the current session. The game reloads the list from storage on startup.

## Copy reports to a PC

Connect the paired Vita to Wi-Fi. With the `vita-agent-bridge` project beside this checkout, run [Get-VitaReports.cmd](../tools/Get-VitaReports.cmd) on the paired PC or use the following command from the project root with the console's address.

```sh
python vita/media/fetch_reports.py --host <Vita-IP>
```

The Windows launcher reads `NFS4_VITA_HOST`, then the first line of the local file `build/vita/report-host.txt`. If neither supplies an address, it prompts for the Vita IP. Keep device addresses out of Git.

Open `build/vita/reports/index.html` to browse the local gallery. Click an image to see its original size. Older captures can include touch coordinates. Use **Show touch points** to toggle their markers. Captures made with the button shortcut have no touch coordinates.

- Add `--id <folder-name>` to copy one report or `--output <folder>` to choose a destination.
- Replace `--host <Vita-IP>` with `--offline` to rebuild the local gallery without connecting.
- Run the same command again after an interruption. The tool checks SHA-256 digests and preserves local edits. Choose an empty destination for a fresh copy. The tool leaves reports on the console.

## Attach a report to an issue

Each folder under `ux0:data/nfs4hs/reports/` has a matching local folder under `build/vita/reports/`. Review the contents before sharing. The game sends nothing automatically.

- `capture.png` is a lossless 960 × 544 RGB frame of about 1.5 MiB without the badge, notifications or keyboard. The `Description` iTXt field contains a copy of the JSON.
- `report.json` includes the notes, local time, build identifier, scene, frame numbers, CPU and GPU frequencies, and controller state. Race reports also include the track slot, race settings, weather, time of day, camera and any available vehicle coordinates.
- `present_intervals_us` holds up to 60 recent presentation intervals in microseconds, oldest first. The history resets after each dialog. GPU execution time requires a separate profiler.

Attach both files together in a ZIP. If sending only the PNG, send the original file so that image compression does not strip the embedded notes.

## Developer checks

Run `vita/media/deploy.py` with `--launch --test-drive --track 7 --frontend 2 --native-scene --issue-test` to exercise the keyboard, review screen, save handler, badge, saved list and PNG preview. Test captures go into `ux0:data/nfs4hs/report-test/`. Pass `--test` to the downloader to retrieve them separately.

For a manual check, enter a description, hide the keyboard, edit one word with Triangle and add steps with Square. Save with Cross. Check the edited text in the list, then verify both `description` and `reproduction` after downloading.
