// Desktop concurrency test: c++ -std=c++17 -pthread switch/log_check.cpp
#include <algorithm>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace {
using Mutex=std::mutex;
using CondVar=std::condition_variable;
using namespace std::chrono_literals;
void mutexLock(Mutex* m){m->lock();}
void mutexUnlock(Mutex* m){m->unlock();}
void condvarWakeOne(CondVar* c){c->notify_one();}
void condvarWait(CondVar* c,Mutex* m){
    std::unique_lock<Mutex> guard(*m,std::adopt_lock);
    c->wait(guard);
    guard.release();
}
struct Thread { void (*entry)(void*); std::thread native; };
int failure=0,created=0,closed=0;
bool R_SUCCEEDED(int rc){return rc==0;}
int threadCreate(Thread* t,void (*entry)(void*),void*,void*,size_t,int,int){
    ++created;t->entry=entry;return failure==1;
}
int threadStart(Thread* t){
    if(failure==2)return 1;
    t->native=std::thread(t->entry,nullptr);
    return 0;
}
void threadWaitForExit(Thread* t){t->native.join();}
void threadClose(Thread* t){assert(!t->native.joinable());++closed;}

Mutex media;
CondVar progress;
std::string output;
size_t next_write=std::string::npos;
unsigned entered=0,finished=0;
bool blocked=false;
size_t write_log(const char* data,size_t size){
    std::unique_lock<Mutex> guard(media);
    ++entered;progress.notify_all();
    // A producer waiting on the SD handle would time out here.
    assert(progress.wait_for(guard,5s,[]{return !blocked;}));
    const size_t n=std::min(size,next_write);
    next_write=std::string::npos;
    output.append(data,n);
    ++finished;progress.notify_all();
    return n;
}
#include "log_writer.inc"
void checkpoint(){
    mutexLock(&log_lock);
    const bool background=request_log_locked(true);
    mutexUnlock(&log_lock);
    if(!background)publish_log();
}
void await(unsigned& count,unsigned target){
    std::unique_lock<Mutex> guard(media);
    assert(progress.wait_for(guard,5s,[&]{return count>=target;}));
}
}

int main(){
    can_start_writer=true;
    append_log("startup");
    assert(publish_log()&&output=="startup\n"&&!created);
    // A short write, newer messages and a full buffer while the SD stalls.
    blocked=true;next_write=3;
    append_log("first");checkpoint();
    await(entered,2);
    const std::string large(log_batch,'x');
    append_log("second");append_log(large.c_str());
    {
        std::lock_guard<Mutex> guard(media);
        blocked=false;progress.notify_all();
    }
    await(finished,3);
    assert(publish_log()&&output=="startup\nfirst\nsecond\n"+large+"\n");
    // A reader briefly denies access. Retry before servicing a fatal flush.
    next_write=0;
    append_log("busy");checkpoint();
    await(finished,4);
    append_log("GPU failure");
    assert(publish_log());
    append_log("exit");checkpoint();
    stop_log_writer();
    append_log("heap");assert(publish_log());
    assert(created==1&&closed==1);
    assert(output=="startup\nfirst\nsecond\n"+large+"\nbusy\nGPU failure\nexit\nheap\n");
    // Neither thread creation nor start failures may strand diagnostics.
    for(failure=1;failure<=2;++failure){
        can_start_writer=true;
        output.clear();
        append_log("fallback");checkpoint();
        append_log(large.c_str());
        append_log("end");checkpoint();
        assert(output=="fallback\n"+large+"\nend\n");
        stop_log_writer();
    }
    assert(created==3&&closed==2);
}
