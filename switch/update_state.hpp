#pragma once
#include <atomic>
#include <cstdio>
#include "../shared/update/update.hpp"

namespace nfs4_update_ui {
enum Code : unsigned {
    Idle, Checking, Current, Available, Downloading, Installed,
    NetworkError, Unpublished, StorageError
};

enum class Task { None, Automatic, Manual, Install };

// The game thread and worker take the same short lock to move jobs between
// them. Only cancellation and progress need to be visible during a transfer.
struct State {
    Code state=Idle;
    Task pending=Task::None;
    bool enabled=false, save=false, committing=false, stopping=false;
    std::atomic<unsigned> epoch{}, percent{};
    nfs4_update::Offer offer{};

    void cancel(){
        if(committing || (state!=Checking && state!=Downloading))return;
        ++epoch;
        pending=Task::None;
        state=state==Downloading ? Available : Idle;
    }
    void action(int command){
        if(stopping || committing)return;
        if(command==1){
            enabled=!enabled;
            save=true;
            if(!enabled && state==Checking)cancel();
        }
        if(command==4)cancel();
        if(state==Checking || state==Downloading || state==Installed)return;
        if(command==2 || (command==5 && enabled && state==Idle)){
            pending=command==5 ? Task::Automatic : Task::Manual;
            state=Checking;
        }else if(command==3 && state==Available){
            pending=Task::Install;
            state=Downloading;
            percent=0;
        }
    }
    unsigned read(char* version) const {
        const bool showOffer=state==Available || state==Downloading || state==Installed;
        if(version)std::snprintf(version,32,"%s",showOffer?offer.version:nfs4_update::Version);
        const unsigned progress=state==Downloading?percent.load():state==Installed?100:0;
        return unsigned(state)|(enabled?256u:0u)|(progress<<16);
    }
};
}
