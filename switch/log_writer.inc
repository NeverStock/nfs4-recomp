// Included by launch.cpp and the desktop test. Producers only touch the
// pending buffer. The writer and explicit flushes serialize on a separate
// mutex so a slow SD operation cannot hold the game thread's log lock.
constexpr size_t log_batch=16384;
Mutex log_lock{},writer_lock{};
CondVar log_wake{};
Thread log_thread{};
std::string pending,outgoing;
bool can_start_writer=false,writer_running=false,requested=false;

bool publish_log(){
    mutexLock(&writer_lock);
    mutexLock(&log_lock);
    pending.swap(outgoing);
    requested=false;
    mutexUnlock(&log_lock);

    const size_t size=outgoing.size();
    const size_t written=size?write_log(outgoing.data(),size):0;
    if(written<size){
        // New records may have arrived during the write. Keep their order
        // and wait for another request rather than spinning on a busy SD.
        mutexLock(&log_lock);
        pending.insert(0,outgoing.data()+written,size-written);
        mutexUnlock(&log_lock);
    }
    outgoing.clear();
    mutexUnlock(&writer_lock);
    return written==size;
}

void log_worker(void*){
    mutexLock(&log_lock);
    while(writer_running){
        if(!requested){
            condvarWait(&log_wake,&log_lock);
            continue;
        }
        mutexUnlock(&log_lock);
        publish_log();
        mutexLock(&log_lock);
    }
    mutexUnlock(&log_lock);
}

bool request_log_locked(bool checkpoint){
    if(checkpoint&&can_start_writer){
        // Only try once, on the first periodic checkpoint after startup.
        can_start_writer=false;
        if(R_SUCCEEDED(threadCreate(&log_thread,log_worker,nullptr,nullptr,0x10000,0x30,-2))){
            if(R_SUCCEEDED(threadStart(&log_thread)))writer_running=true;
            else threadClose(&log_thread);
        }
    }
    if(!writer_running)return false;
    if(!requested){
        requested=true;
        condvarWakeOne(&log_wake);
    }
    return true;
}

void append_log(const char* line){
    mutexLock(&log_lock);
    pending.append(line).push_back('\n');
    const bool sync=pending.size()>=log_batch&&!request_log_locked(false);
    mutexUnlock(&log_lock);
    if(sync)publish_log();
}

void stop_log_writer(){
    mutexLock(&log_lock);
    can_start_writer=false;
    const bool join=writer_running;
    writer_running=false;
    if(join)condvarWakeOne(&log_wake);
    mutexUnlock(&log_lock);
    if(join){
        threadWaitForExit(&log_thread);
        threadClose(&log_thread);
    }
    // The caller flushes any remaining records synchronously.
}
