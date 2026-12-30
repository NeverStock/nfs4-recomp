"""Exercise GXM culling across reflected views and two-sided draws without a Vita."""
import argparse
from pathlib import Path
import subprocess
import tempfile


MESH = Path(__file__).resolve().parents[1] / 'vita/gxm/mesh.cpp'
DRIVER = r'''
#include <cassert>
#include <initializer_list>
enum SceGxmCullMode { SCE_GXM_CULL_NONE, SCE_GXM_CULL_CW, SCE_GXM_CULL_CCW };
SceGxmCullMode scene_cull, view_cull, bound_cull, actual;
struct Driver { int gxm_context; } device, *driver = &device;
unsigned changes;
void sceGxmSetCullMode(int, SceGxmCullMode mode) {
    ++changes;
    actual = mode;
}
'''
TEST = r'''
int main() {
    constexpr auto none = SCE_GXM_CULL_NONE;
    constexpr auto cw = SCE_GXM_CULL_CW;
    constexpr auto ccw = SCE_GXM_CULL_CCW;
    for (auto reference : {cw, ccw, none}) {
        scene_cull = reference;
        bound_cull = actual = none;
        const auto reflected = reference == cw ? ccw : reference == ccw ? cw : none;
        for (bool mirror : {false, true, true, false, true, false}) {
            set_scene_winding(mirror);
            assert(scene_cull == reference);
            for (bool car : {false, true, false, true, true, false}) {
                for (bool single_sided : {true, true, false, false, true}) {
                    auto expected = single_sided ? (!car && mirror ? reflected : reference) : none;
                    auto count = changes + (expected != actual);
                    if (car) set_car_cull(single_sided);
                    else set_scene_cull(single_sided);
                    assert(actual == expected && changes == count);
                }
            }
        }
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default='clang++')
    args = parser.parse_args()
    code = MESH.read_text(encoding='utf-8')
    start = code.index('void set_scene_winding(')
    end = code.index('void end()', start)
    with tempfile.TemporaryDirectory() as folder:
        source = Path(folder) / 'winding.cpp'
        exe = source.with_suffix('.exe')
        source.write_text(DRIVER + code[start:end] + TEST, encoding='utf-8')
        subprocess.run([args.compiler, '-std=c++17', source, '-o', exe], check=True)
        subprocess.run([exe], check=True)
    print('GXM winding tests passed for CW, CCW and the no-cull fallback')


if __name__ == '__main__':
    main()
