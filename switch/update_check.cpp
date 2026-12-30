// Run on the host with a C++17 compiler. All writes stay in a fresh temp folder.
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include "update_install.hpp"
#include "update_state.hpp"

int main(){
    using namespace nfs4_switch_update;
    namespace fs=std::filesystem;
    using namespace nfs4_update_ui;
    State queue;
    char version[32];
    queue.action(5);
    assert(queue.pending==Task::None && queue.read(version)==Idle);
    assert(!std::strcmp(version,nfs4_update::Version));
    queue.action(2); // Manual check is allowed when automatic checks are off.
    assert(queue.pending==Task::Manual && queue.read(version)==Checking);
    queue.action(4);
    assert(queue.pending==Task::None && queue.epoch==1 && queue.state==Idle);
    queue.action(1);
    assert(queue.save && queue.read(version)==(Idle|256u));
    queue.action(5);
    assert(queue.pending==Task::Automatic && queue.state==Checking);
    queue.action(1);
    assert(!queue.enabled && queue.pending==Task::None && queue.epoch==2);
    queue.action(3); // Never install without a verified offer.
    assert(queue.pending==Task::None);
    queue.state=Available;
    std::strcpy(queue.offer.version,"0.10.0");
    queue.action(0);
    assert(queue.read(version)==Available && !std::strcmp(version,"0.10.0"));
    queue.action(3);
    queue.percent=56;
    assert(queue.pending==Task::Install && queue.read(version)==(Downloading|(56u<<16)));
    queue.action(4);
    assert(queue.state==Available && queue.epoch==3 && queue.pending==Task::None);
    queue.action(3);
    queue.committing=true;
    queue.action(4);
    assert(queue.epoch==3 && queue.state==Downloading);
    queue.committing=false;
    queue.pending=Task::None;
    queue.state=Installed;
    queue.action(3);
    assert(queue.pending==Task::None && queue.read(version)==(Installed|(100u<<16)));
    auto nonce=std::chrono::steady_clock::now().time_since_epoch().count();
    auto dir=fs::temp_directory_path()/("nfs4-switch-update-"+std::to_string(nonce));
    if(!fs::create_directory(dir))return 2;
    const auto pwd=fs::current_path();
    fs::current_path(dir);

    assert(automatic("off"));
    assert(set_automatic(false,"off") && !automatic("off"));
    assert(set_automatic(true,"off") && automatic("off"));
    assert(!set_automatic(false,"absent/off"));
    auto now=std::time(nullptr);
    assert(due(now,"checked"));
    checked(now,"checked");
    assert(!due(now+86399,"checked") && due(now+86400,"checked"));
    assert(due(now-60,"checked"));
    std::ofstream("checked")<<"bad clock";
    assert(due(now,"checked"));

    auto read=[](const char* file){std::string s; std::ifstream(file)>>s; return s;};
    std::ofstream("card.sav")<<"save";
    std::ofstream("game")<<"old";
    std::ofstream("new")<<"updated";
    assert(install_verified("game","new","absent/backup")==Swap::Kept);
    assert(read("game")=="old" && read("new")=="updated");
    assert(install_verified("game","missing","backup")==Swap::Kept);
    assert(read("game")=="old");
    assert(install_verified("game","new","backup")==Swap::Installed);
    assert(read("game")=="updated" && read("backup")=="old");
    std::ofstream("new")<<"second";
    assert(install_verified("game","new","backup")==Swap::Installed);
    assert(read("game")=="second" && read("backup")=="updated");
    assert(read("card.sav")=="save");
    fs::current_path(pwd);
    for(const char* file: {"game","backup","checked","card.sav"})fs::remove(dir/file);
    fs::remove(dir);
    std::puts("PASS Switch menu commands, cancellation, settings, timestamps, upgrade and rollback");
}
