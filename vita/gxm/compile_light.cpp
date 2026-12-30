// Generate with the same open-shacccg library as compile_road.cpp.
// Fragment interface compatible with SDL2's texture_f (TEXCOORD0, COLOR0).
// RGB = texture.rgb * interpolatedLight.rgb * 2, alpha = texture.a * color.a.
// Double in floating point so a 192 light can brighten a dark texel by 1.5x.
#include "usse/usse.hpp"
#include "gxp/gxp_writer.hpp"
#include <cstdio>
#include <vector>
using namespace vsc;
int main(int argc,char** argv){
    if(argc!=2)return 1;
    // Main phase, texture fetch wait, RGB scaling, two float4 -> half4
    // conversions and the final half4 product. Preserve coverage in W.
    uint64_t words[]={0xfa44070000000000ULL,0xf800094000000000ULL,0,0,
                      0x40c00dbcaf998002ULL,0x40800dbcafb98206ULL,0x10a4478600040f7cULL};
    for(uint8_t pair=0;pair<2;++pair){
        usse::V32NmadSemantic scale{};
        scale.op=usse::VectorOp::Add;
        scale.dst=scale.src1=scale.src2={usse::RegisterBank::PrimaryAttribute,pair};
        scale.dest_mask=pair?1:3;
        if(!usse::encode_semantic(scale,&words[2+pair]))return 2;
    }
    const uint8_t interface[32]={0,0,0,0,0,0,0,0,0,0,1,4,1,0,1,0,
                                 4,0,0,0,0,0xa9,0xd0,14,0,0,0,0,0xf0,0,0,0};
    const uint8_t extension[8]={0x30};
    const uint16_t queries[16]={0x301};
    const gxp::ParameterDesc sampler={"tex",2,0,4,0,1,0,1,0};
    gxp::ProgramImage image{};
    image.type=gxp::ProgramType::Fragment;image.minor_version=5;image.sdk_version=0x0350;
    image.program_flags=0x00181805;image.texunit_flags[0]=1;
    image.interface_block=interface;image.interface_block_size=sizeof(interface);
    image.fragment_interface_extension=extension;image.fragment_interface_extension_size=sizeof(extension);
    image.primary_instructions=words;image.primary_instruction_count=sizeof(words)/sizeof(words[0]);
    image.sampler_query_info=queries;image.sampler_query_info_count=16;
    image.parameters=&sampler;image.parameter_count=1;
    image.primary_register_count=8;image.compiler_version_raw=0x00033dc0;
    std::vector<uint8_t> binary(gxp::required_size(image));
    if(binary.empty()||!gxp::write_program(image,binary.data(),binary.size()))return 3;
    auto* f=std::fopen(argv[1],"wb");if(!f)return 4;
    for(size_t i=0;i<binary.size();++i)std::fprintf(f,"0x%02x,%c",binary[i],i%16==15?'\n':' ');
    return std::fclose(f)!=0;
}
