// Build the weighted road vertex program with the same COLOR0/TEXCOORD0
// interface as mesh_program.inc, including the alpha-tested depth pass.
#include "backend/machine_ir.hpp"
#include "gxp/gxp_writer.hpp"
#include <cstdio>
#include <vector>
using namespace vsc;
using namespace vsc::backend;
int main(int argc,char** argv){
    if(argc!=2)return 1;
    MachineProgram code;
    const auto xyz=code.make_value<MachineType::F32>(MachineRegisterClass::Gpi);
    const auto offset=code.make_value<MachineType::F32>(MachineRegisterClass::Gpi);
    const auto pair=code.pair(xyz,offset);
    if(!code.emit<MachineOpcode::Phase>())return 2;
    for(int reg:{2,3,4}){
        if(!code.emit_config<MachineOpcode::Move>(static_cast<uint8_t>(usse::DataType::F32),
             machine_move_config(3,4,0,true,false),code.physical(machine_vertex_output(reg),MachineType::F32),
             code.physical(machine_primary(reg),MachineType::F32)))return 3;
    }
    const auto pack=machine_pack_subop(usse::PackFormat::F32,usse::PackFormat::F32);
    if(!code.emit_config<MachineOpcode::Pack>(pack,machine_pack_config(7),xyz,
        code.physical(machine_primary(0),MachineType::F32),code.physical(machine_primary(1),MachineType::F32))||
       !code.emit_config<MachineOpcode::Pack>(pack,machine_pack_config(15),offset,
        code.physical(machine_secondary(6),MachineType::F32),code.physical(machine_secondary(7),MachineType::F32)))return 4;
    const uint8_t rows[]={4,2,0,1};
    for(unsigned i=0;i<4;++i){
        auto dst=i<2?code.make_value<MachineType::F32>(MachineRegisterClass::VmadAccumulator):
                     code.physical(machine_vertex_output(i-2),MachineType::F32);
        if(!code.emit_config<MachineOpcode::Vmad>(uint8_t(i),machine_vmad_config(i<2?15:3,i<2),dst,
            code.physical(machine_secondary(rows[i]),MachineType::F32),pair))return 5;
    }
    if(!code.emit<MachineOpcode::Emit>())return 6;
    MachineCompileResult words;
    if(!compile_machine_program(code,words)){std::puts(words.error.c_str());return 7;}
    static const uint8_t interface[32]={255,3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x18,0,10,1};
    const gxp::ParameterContainerDesc containers[]={{14,0,0,16}};
    const gxp::ParameterDesc params[]={{"aPosition",0,0,4,0,11,0,1,0},{"aColor",0,0,4,0,1,0,1,4},
        {"aTexcoord",0,0,4,0,14,0,1,8},{"clipBasis",1,0,4,14,0,0,4,0}};
    gxp::ProgramImage image{};
    image.type=gxp::ProgramType::Vertex;image.minor_version=5;image.sdk_version=0x0300;
    image.program_flags=0x00190000;image.buffer_flags=0x10000000;image.primary_phase_count=1;
    image.interface_block=interface;image.interface_block_size=sizeof(interface);
    image.primary_instructions=words.words.data();image.primary_instruction_count=words.words.size();
    image.containers=containers;image.container_count=1;image.parameters=params;image.parameter_count=4;
    image.primary_register_count=10;image.secondary_register_count=16;
    image.default_uniform_buffer_count=16;image.compiler_version_raw=0x00033a90;
    image.vertex_primary_padding_word=true;
    std::vector<uint8_t> binary(gxp::required_size(image));
    if(binary.empty()||!gxp::write_program(image,binary.data(),binary.size()))return 8;
    auto* f=std::fopen(argv[1],"wb");if(!f)return 9;
    for(size_t i=0;i<binary.size();++i)std::fprintf(f,"0x%02x,%c",binary[i],i%16==15?'\n':' ');
    return std::fclose(f)!=0;
}
