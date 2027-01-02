"""Check the Vita camera staging functions against an immediate command stream."""
from pathlib import Path
import argparse
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PRELUDE = r"""
#include <cassert>
#include <cstdio>
#include <deque>
#include <vector>

using RoadUniform = int;
struct Memory {} ram;
struct Batch { int item; const int* matrix; };
struct PreparedBlock { std::vector<Batch> batches; std::vector<int> vertices; };
std::vector<Batch> batches;
std::vector<int> mesh_vertices,vertices,race_effects,expected,actual;
std::deque<RoadUniform> road_uniforms;
struct Worker {
    std::vector<int> pending;
    void drain(){
        for(int item:pending){
            road_uniforms.push_back(item+101);
            mesh_vertices.push_back(item);
            batches.push_back({item,&road_uniforms.back()});
        }
        pending.clear();
    }
} preparation;
struct Renderer {bool ready=true;bool loaded(){return ready;}} race_renderer;
bool bound=true,camera_open=false,mesh_available=true,camera_start=false;
bool capture=false,has_camera=true;
unsigned scene=420;
bool race_test_enabled(){return true;}
bool full_race_test(){return !capture;}
void submit_geometry();
void submit_race_scene(int,Memory&,unsigned,unsigned);
"""
CHECK = r"""
bool expect_transient;
int count;
void submit_geometry(){
    finish_race_camera(false);
    preparation.drain();
    assert(batches.size()==mesh_vertices.size());
    for(unsigned i=0;i<batches.size();++i){
        const auto& b=batches[i];
        assert(mesh_vertices[i]==b.item&&*b.matrix==b.item+101);
        actual.push_back(b.item);
    }
    batches.clear();
    mesh_vertices.clear();
    road_uniforms.clear();
}
void submit_race_scene(int view,Memory& m,unsigned effects,unsigned triangles){
    assert(!camera_stage.memory && &m==&ram&&view==2&&effects==33&&triangles==18);
    assert(camera_stage.transient==expect_transient);
    ++count;
    if(!has_camera)return;
    submit_geometry();
    actual.push_back(-1);
}
int main(){
    for(bool* barrier:{&camera_open,&camera_start,&capture}){
        *barrier=true;
        assert(!stage_race_camera(2,ram,33,18));
        *barrier=false;
    }
    for(unsigned test=0;test<10000;++test){
        int background=test%29,effects=(test/7)%97;
        int split=test%(effects+2);
        has_camera=test%17!=0;
        count=0;
        expect_transient=split>=effects;
        expected.clear();
        actual.clear();
        for(int i=0;i<background;++i){
            preparation.pending.push_back(i);
            expected.push_back(i);
        }
        if(has_camera)expected.push_back(-1);
        assert(stage_race_camera(2,ram,33,18));
        for(int i=0;i<effects;++i){
            if(i==split)submit_geometry();
            preparation.pending.push_back(i+200);
            expected.push_back(i+200);
        }
        finish_race_camera(true);
        assert(!camera_stage.memory&&!camera_stage.transient&&count==1);
        submit_geometry();
        assert(actual==expected);
    }
    std::puts("PASS 10000 camera passes including split submissions and missing geometry");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    src = (ROOT / 'vita/renderer_gxm.cpp').read_text(encoding='utf-8')
    start = src.index('struct CameraStage {')
    end = src.index('#endif', start)
    flags = ['-fsanitize=address,undefined'] if args.sanitize else []
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / 'test.cpp'
        binary = Path(temp) / 'test'
        source.write_text(PRELUDE + 'namespace {\n' + src[start:end] + CHECK, encoding='utf-8')
        subprocess.run([args.compiler, '-std=c++17', '-O2', *flags, source, '-o', binary], check=True)
        subprocess.run([binary], check=True)


if __name__ == '__main__':
    main()
