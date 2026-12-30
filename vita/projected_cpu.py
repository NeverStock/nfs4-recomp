"""Inline provenance tests while retaining the PC arithmetic for subpixel values."""
from translate import write

def generate(out, methods):
    header=['#pragma once','#include "game.hpp"','#include "projected_state.hpp"','namespace nfs4vita {']
    header.extend('void PgxpCpu_'+name+'('+args+');' for name,args,_ in methods)
    header+=['}', 'namespace nfs4vita::projected_cpu {','using namespace projection_tags;']
    aliases=[]
    for name,args,argnames in methods:
        if name=='Reset':continue
        call='PgxpCpu_'+name+'('+', '.join(argnames)+');'
        if name in ('Const','Lui','Invalidate'):
            body='if(rt)regs.set(rt,false);'
        elif name=='InvalidateProduct':
            body='regs.special=0;'
        elif name in ('Lw','Lh'):
            body='if(!rt)return; const bool has=word(address); if(!has&&!regs.has(rt))return; if(regs.set(rt,has))'+call
        elif name in ('Sw','InvalidateMem'):
            body=('if(regs.has(rt))'+call+' else ' if name=='Sw' else '')+'word(address)=0;'
        elif name=='Sh':
            body='if(regs.has(rt)||word(address)){ if(!regs.has(rt))scalar(rt,value); '+call+' }'
        elif name=='Lwc2':
            body='if(word(address))'+call+' else clear_coprocessor(rt,value);'
        elif name=='Swc2':
            body='if(coprocessor_precise(rt))'+call+' else word(address)=0;'
        elif name=='Mfc2':
            body='if(rt && regs.set(rt,coprocessor_precise(rd)))'+call
        elif name=='Mtc2':
            body='if(regs.has(rt))'+call+' else clear_coprocessor(rd,value);'
        elif name in ('Mfhi','Mflo','Move'):
            src={'Mfhi':'32','Mflo':'33','Move':'rs'}[name]
            body=f'if(rd && regs.copy(rd,{src}))'+call
        elif name in ('Mthi','Mtlo'):
            dest=32 if name=='Mthi' else 33
            body=f'if(regs.copy({dest},rs))'+call
        elif name in ('Add','Sub','Bitwise','Slt','Sltu','Mult','Div'):
            read='const auto inputs=RegisterTags::bit(rs)|RegisterTags::bit(rt); '
            if name in ('Mult','Div'):
                body=read+'if(!(regs.general&inputs)&&!regs.special)return; '
                assign='regs.special=lhs||rhs?3u:0u;'
            else:
                body=read+'if(!rd||!(regs.general&(inputs|RegisterTags::bit(rd))))return; '
                assign='regs.set(rd,lhs||rhs);'
            body+='const bool lhs=regs.has(rs),rhs=regs.has(rt); '+assign
            body+=' if(lhs||rhs){if(!lhs)scalar(rs,rsVal); if(!rhs)scalar(rt,rtVal); '+call+' }'
        elif name in ('Sll','Sra','Srl'):
            body='if(rd && regs.copy(rd,rt))'+call
        elif name in ('Addi','Andi','Ori','Slti','Sltiu'):
            body='if(rt && regs.copy(rt,rs))'+call
        else:
            raise ValueError('Unknown precision instruction '+name)
        header.append(f'inline void {name}({args}) '+'{ '+body+' }')
        aliases.append('#define PgxpCpu_'+name+' projected_cpu::'+name)
    header.append(r'''
#ifdef NFS4_DIRECT_DRAWS
// Keep the bus access and its subpixel provenance in one call. The scalar
// path touches only the tag byte and register mask. A genuine projected
// value still follows the original precision operation.
template<class T> __attribute__((noinline)) inline u32 read_tagged_slow(Memory& mem,u32 a,unsigned rt){
    const u32 value=sizeof(T)==4?mem.ReadU32(a):u32(T(mem.ReadU16(a)));
    if(rt){
        const u32 bit=1u<<rt;
        if(!word(a))regs.general&=~bit;
        else{
            regs.general|=bit;
            if constexpr(sizeof(T)==4)PgxpCpu_Lw(rt,a,value);
            else PgxpCpu_Lh(rt,a,value);
        }
    }
    return value;
}
// Keep the overwhelmingly common cached, scalar RAM path a leaf on ARM.
// Mirrored RAM, scratchpad, devices, cross-boundary reads and precise words
// all retain the same byte access and provenance rules as before.
template<class T> __attribute__((noinline)) inline u32 read_tagged(Memory& mem,u32 a,unsigned rt){
    const u32 off=a-0x80000000u;
    if(__builtin_expect(off<=ram_bytes-sizeof(T) && !words[off>>2],1)){
        if(rt)regs.general&=~(1u<<rt);
        return mem.primary_scalar<T>(off);
    }
    return read_tagged_slow<T>(mem,a,rt);
}
__attribute__((noinline)) inline void write_tagged(Memory& mem,u32 a,unsigned rt,u32 value){
    mem.WriteU32(a,value);
    if(regs.general&(1u<<rt))PgxpCpu_Sw(rt,a,value);
    else word(a)=0;
}
#endif
''')
    write(out/'projected_cpu.hpp','\n'.join(header+['}']+aliases)+'\n')
