#include "backend/machine_ir.hpp"
#include "backend/shader_profiles.hpp"
#include "gxp/gxp_writer.hpp"
#include <cstdio>
#include <vector>
using namespace vsc;
using namespace vsc::backend;
int main(int argc,char **argv){
    if(argc!=2&&argc!=3)return 1;
    MachineProgram code;
    if(!code.emit<MachineOpcode::Phase>())return 2;
    // POSITION.xyzw, COLOR0.rgba and TEXCOORD0.xy are precomputed by the game.
    for(int i: {0,2,4,6,8}){
        bool moved=code.emit_config<MachineOpcode::Move>(static_cast<unsigned char>(usse::DataType::F32),
            machine_move_config(3,4,0,true,false),
            code.physical(machine_vertex_output(i/2),MachineType::F32),
            code.physical(machine_primary(i/2),MachineType::F32));
        if(!moved)return 3;
    }
    if(!code.emit<MachineOpcode::Emit>())return 4;
    MachineCompileResult words;
    if(!compile_machine_program(code,words)){std::puts(words.error.c_str());return 5;}
    static const uint8_t interface[32]={255,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x18,0,10,1};
    const gxp::ParameterDesc attributes[]={{"aPosition",0,0,4,0,11,0,1,0},{"aColor",0,0,4,0,1,0,1,4},{"aTexcoord",0,0,4,0,14,0,1,8}};
    gxp::ProgramImage image{};
    image.type=gxp::ProgramType::Vertex;image.sdk_version=0x0165;image.program_flags=0x00090004;
    image.primary_phase_count=1;image.interface_block=interface;image.interface_block_size=32;
    image.primary_instructions=words.words.data();image.primary_instruction_count=words.words.size();
    image.parameters=attributes;image.parameter_count=3;image.primary_register_count=10;
    image.compiler_version_raw=0x0002df30;image.vertex_primary_padding_word=true;
    std::vector<unsigned char> binary(gxp::required_size(image));
    if(binary.empty()||!gxp::write_program(image,binary.data(),binary.size()))return 6;
    auto *f=std::fopen(argv[1],"wb");if(!f)return 7;
    bool ok=std::fwrite(binary.data(),1,binary.size(),f)==binary.size();
    if(std::fclose(f)||!ok)return 8;
    if(argc==3){
        IrCompileResult mask;
        if(!compile_fragment_texture_tint_alpha_discard({"cut",1,0},{"tint",2},{"tex",0},0,0,mask)){
            std::puts(mask.error.c_str());return 9;
        }
        f=std::fopen(argv[2],"wb");if(!f)return 10;
        ok=std::fwrite(mask.gxp.data(),1,mask.gxp.size(),f)==mask.gxp.size();
        return std::fclose(f)||!ok;
    }
    return 0;
}
