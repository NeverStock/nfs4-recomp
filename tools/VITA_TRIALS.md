# PS Vita performance trials

The trial builder reuses a projected, direct, LTO build and recompiles selected
translation units in a separate build directory. It does not replace the normal
VPK. Use the same source revision and compiler for the base archive and all
experiments. The host checks need the corresponding development host objects.
Commands below use PowerShell with the project root as the current directory.

Set `$python` to the local Python executable, `$base` to the existing build,
`$sdk` to VitaSDK, `$cpp` to LLVM-MinGW clang++, `$disc` to the game image,
`$device` to the address of the paired Vita and `$lab` to a new output directory.
Set `$scratch` to a separate compiler workspace outside `$base`.

## Run the correctness checks

```powershell
& $python tools/vita_matrix_host.py $base $disc --compiler $cpp --mode capture --output "$lab/capture"
& $python tools/check_vita_trials.py $base "$lab/capture" $disc $cpp "$lab/checks" --tracks 0 2 7
& $python tools/vita_matrix_host.py $base $disc --compiler $cpp --mode pgo --output "$lab/pgo"
```

The capture generates fixed-clock references including a driving input stream.
Replays compare the sampled state of every car before applying controls and
check the captured images byte for byte. This validates the host code paths.
The ARM contact implementation compares its first 2,048 contact sets against
the scalar computation on the console. GXM mode 8 validates the colour stream
by comparing rendered samples before activating the path. A fallback with
zero hits is recorded as an unused trial.

## Compare runtime changes

```powershell
& $python tools/build_vita_trial.py $base "$scratch/trials" trials "$lab/trials.vpk" --sdk $sdk
& $python tools/bench_vita_trials.py $device --output "$lab/hardware" --package "$lab/trials.vpk" --modes 0 1 2 3 4 5 7 8 --tracks 0
& $python tools/bench_vita_trials.py $device --output "$lab/rerun" --package "$lab/trials.vpk" --modes 4 2 0 --tracks 0
```

| Mode | Change relative to mode 0 |
|---|---|
| 0 | Instrumented control in the same executable |
| 1 | Two independent buffers for asynchronous scene object projections |
| 2 | NEON for the four contact points of each vehicle |
| 3 | Background processing of visible vehicle part transforms and depth offsets |
| 4 | Cache recurring schedule callbacks by slot and address, invalidated on overlay changes |
| 5 | Demand-first streaming, limited read-ahead and bounded retry for late sectors |
| 7 | Compact membership bitmap for visibility reads |
| 8 | Broadcast a constant body colour through a zero-stride GXM stream |

The experimental sources are generated under `source/vita` in the trial scratch
directory. Only the one-shot test marker selects a mode. Do not run two device
jobs simultaneously. A full race includes two laps, the finish and 60 result
frames. Use `--require-60` to return failure after all jobs if any misses
occur. Without it, the command still records the verdict per race. Replace
the address with `--recheck` to validate the saved evidence offline.

## Check the combination

After measuring modes 2 and 4 separately, build the combined package from
the same base. It includes the contact and schedule changes without the
experimental renderer or the mode selector.

```powershell
& $python tools/check_vita_trials.py $base "$lab/capture" $disc $cpp "$lab/combined-checks" --tracks 0 2 7 --combined
& $python tools/build_vita_trial.py $base "$scratch/combined" combined "$lab/combined.vpk" --sdk $sdk
& $python tools/bench_vita_trials.py $device --output "$lab/hardware" --package "$lab/combined.vpk" --tracks 0 2 7
```

## Compare profile-guided optimisation on ARM

Use different work directories for the unprofiled reference and the training
run. The build using the profile must reuse the exact training work directory.
The five selected translation units use normal object code for both timing
runs, while the rest of the archive retains LTO. Exclude the training run
from performance comparisons.

```powershell
& $python tools/build_vita_trial.py $base "$scratch/gcc" train "$lab/train.vpk" --sdk $sdk
& $python tools/bench_vita_trials.py $device --output "$lab/hardware" --package "$lab/train.vpk" --tracks 0
& $python tools/fetch_vita_training.py $device "$scratch/gcc" "$lab/hardware/train/track-00"
& $python tools/build_vita_trial.py $base "$scratch/gcc" use "$lab/use.vpk" --sdk $sdk
& $python tools/build_vita_trial.py $base "$scratch/plain" plain "$lab/plain.vpk" --sdk $sdk
& $python tools/bench_vita_trials.py $device --output "$lab/hardware" --package "$lab/plain.vpk" --tracks 2 7
& $python tools/bench_vita_trials.py $device --output "$lab/hardware" --package "$lab/use.vpk" --tracks 2 7
& $python tools/analyse_vita_trials.py $lab
```

The fetcher checks the file hash and accepts only a bounded stream with the
five known GCDA file names. Cross-check `runs.csv` with the `trial-result.json`
and `display-profile.json` files in each run directory. Compare against the
control for the same build family. Autopilot trajectories can vary, so retain
both raw and normalised counts and report repeat runs separately.

After a device series launch the chosen normal package without a test marker
using the standard Vita deployment tool. The trial packages are for experiments.

