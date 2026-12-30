#pragma once
#include <cstdint>

namespace nfs4::graphics {
using uint=std::uint32_t;
// MPause_Logic may run several times per display field, or skip fields
// during a redraw. Use the display clock for auto-repeat, not the number
// of input queries. Keep one due step until the next menu update.
struct PauseSliderInput {
    static constexpr uint delay=20,period=8;
    static constexpr uint left=0x800,right=0x1000;
    uint held=0,pending=0;
    uint pressed=0,next=0,queued=0;
    bool blocked=false;

    void cancel(){
        pending=0;
        blocked=true;
    }
    void sample(uint dpad,uint now){
        uint key=dpad==0x80?left:dpad==0x20?right:0u;
        if(dpad!=0&&key==0){
            cancel(); // conflicting directions or vertical navigation
        }else if(key!=0&&key!=held){
            pending=key;
            blocked=false;
            pressed=queued=now;
            next=delay;
        }else if(held!=0&&!blocked){
            // The release field itself is not part of the hold. Account
            // for the preceding fields even if a redraw skipped a sample.
            uint elapsed=now-pressed;
            if(elapsed>=next+(key!=0?0u:1u)){
                uint age=elapsed-(key!=0?0u:1u);
                pending=held;
                queued=now;
                next=age+period-(age-delay)%period;
            }
        }
        held=key;
    }
    uint poll(uint now){
        uint key=pending;
        pending=0;
        return now-queued<delay?key:0u;
    }
};

struct PauseSliderScale {
    uint initial=0,limit=0;
    void reset(){initial=limit=0;}
    uint target(uint value,uint maximum,bool increase){
        if(maximum==0)return 0;
        if(value>maximum)value=maximum;
        if(maximum!=limit){
            initial=value;
            limit=maximum;
        }
        // Both pause widgets draw floor(value * 15 / maximum) filled
        // cells. Preserve an old off-grid setting when stepping back.
        uint cell=value*15/maximum;
        uint dest=increase?(cell<15?cell+1:15u):(cell!=0?cell-1:0u);
        if(dest!=cell&&dest==initial*15/maximum)return initial;
        return (dest*maximum+14)/15;
    }
};

// Collect edges at display time. A redraw may have several input polls
// or no poll at all. Navigation keeps the original button priority.
struct PauseInput {
    PauseSliderInput slider;
    PauseSliderScale scale;
    uint down=0,pending=0,pressed=0;

    void sample(uint dpad,uint now){
        slider.sample(dpad,now);
        uint vertical=dpad&0x50u;
        uint edge=vertical&~down;
        down=vertical;
        if(edge!=0&&down!=0x50u){
            pending=edge==0x10?0x200u:0x400u;
            pressed=now;
        }
    }
    uint navigation(uint decoded,uint now){
        if(pending==0)return decoded;
        uint age=now-pressed;
        if(decoded!=0||age>20){
            pending=0;
            return decoded;
        }
        if(down!=0||age<3)return 0;
        uint result=pending;
        pending=0;
        return result;
    }
    uint direction(uint decoded,bool sliding,uint now){
        if(!sliding){
            slider.cancel();
            scale.reset();
            return navigation(decoded,now);
        }
        if(decoded==0x800u||decoded==0x1000u)decoded=0;
        uint other=navigation(decoded,now);
        if(other!=0||pending!=0){
            slider.cancel();
            scale.reset();
            return other;
        }
        return slider.poll(now);
    }
    uint target(uint value,uint maximum,bool increase){
        return scale.target(value,maximum,increase);
    }
};
}
