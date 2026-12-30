"""Real AI controllers on a host-only single-player grid (no control override)."""


def with_opponents(source):
    anchor = '    m.WriteU32(race_setup+4,2);'
    if source.count(anchor) != 1:
        raise ValueError('Unexpected full race setup')
    return source.replace(anchor, anchor + r'''
    // Reproduce the game's single-player grid using the player's car
    // record as a valid model and different grid positions for each AI.
    const unsigned opponents=3;
    const u32 first=race_setup+0x3d4;
    m.WriteU32(race_setup+0x18,0);
    m.WriteU32(race_setup+0xbc,1);
    m.WriteU32(race_setup+0x3cc,opponents);
    m.WriteU32(race_setup+0x3c4,opponents+1);
    m.WriteU32(first+0x54,opponents+1);
    for(unsigned i=1;i<=opponents;i++){
        const auto dest=first+i*0xb4;
        for(unsigned j=0;j<0xb4;j+=4)m.WriteU32(dest+j,m.ReadU32(first+j));
        m.WriteU32(dest+4,2);
        m.WriteU32(dest+0x54,i);
    }
''')
