#pragma once
#include <windows.h>
#include <process.h>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <deque>
#include <cstring>

namespace gra_audio {
constexpr unsigned MiB=1024u*1024u;
constexpr unsigned max_file=24*MiB, warm_limit=240*MiB, demand_limit=128*MiB;
constexpr size_t entry_limit=12288, queue_limit=8192;

struct blob {
    unsigned size;
    void* bytes;
    explicit blob(unsigned n): size(n),bytes(HeapAlloc(GetProcessHeap(),0,n)) {}
    ~blob() { if (bytes) HeapFree(GetProcessHeap(),0,bytes); }
    blob(const blob&)=delete;
};
using view=std::shared_ptr<const blob>;
struct job {
    std::string path;
    unsigned size;
    bool warm;
};

// Private immutable compressed bytes. Only the loader touches the OS in this class.
// The caller resolves the effective loose filename through X-Ray before queueing.
class store {
    struct item { view data; bool warm; };
    std::map<std::string,item,std::less<>> files;
    std::deque<job> queue;
    std::deque<std::string> fifo;
    std::mutex guard;
    std::condition_variable wake;
    HANDLE worker=nullptr;
    bool quitting=false;
    unsigned warm_used=0,demand_used=0;

    static view read_file(const job& j) {
        HANDLE h=CreateFileA(j.path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if(h==INVALID_HANDLE_VALUE) return {};
        LARGE_INTEGER size={};
        DWORD n=0;
        std::shared_ptr<blob> b;
        if(GetFileSizeEx(h,&size) && size.QuadPart==j.size) {
            b=std::make_shared<blob>(j.size);
            if(!b->bytes || !ReadFile(h,b->bytes,j.size,&n,nullptr) || n!=j.size) b.reset();
        }
        CloseHandle(h);
        return b;
    }
    // Eviction runs only on the loader. Never remove the storage of a live reader.
    bool make_room(unsigned n) {
        size_t attempts=fifo.size();
        while(demand_used+n>demand_limit && attempts--) {
            auto f=files.find(fifo.front());
            if(f!=files.end() && f->second.data && !f->second.warm) {
                if(f->second.data.use_count()==1) {
                    demand_used-=f->second.data->size;
                    files.erase(f);
                } else fifo.push_back(fifo.front());
            }
            fifo.pop_front();
        }
        return demand_used+n<=demand_limit;
    }
    void loop() {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        for(;;) {
            job j;
            {
                std::unique_lock<std::mutex> lock(guard);
                wake.wait(lock,[this]{return quitting || !queue.empty();});
                if(quitting) return;
                j=std::move(queue.front()); queue.pop_front();
                if(j.warm ? warm_used+j.size>warm_limit : !make_room(j.size)) {
                    files.erase(j.path); continue;
                }
            }
            auto data=read_file(j);
            std::lock_guard<std::mutex> lock(guard);
            if(quitting) return;
            if(!data) { files.erase(j.path); continue; }
            files.find(j.path)->second.data=std::move(data);
            if(j.warm) warm_used+=j.size;
            else { demand_used+=j.size; fifo.push_back(j.path); }
        }
    }
    static unsigned __stdcall run(void* self) { static_cast<store*>(self)->loop();return 0; }
public:
    bool start() {
        std::lock_guard<std::mutex> lock(guard);
        if(worker) return true;
        quitting=false;
        worker=reinterpret_cast<HANDLE>(_beginthreadex(nullptr,0,run,this,0,nullptr));
        return worker!=nullptr;
    }
    void stop() {
        {
            std::lock_guard<std::mutex> lock(guard);
            if(!worker) return;
            quitting=true;
        }
        wake.notify_one();
        WaitForSingleObject(worker,INFINITE);
        CloseHandle(worker);
        std::lock_guard<std::mutex> lock(guard);
        worker=nullptr;
        queue.clear(); files.clear(); fifo.clear(); warm_used=demand_used=0;
    }
    ~store() { stop(); }
    // Small loose files were fully read by CFileReader already.
    void remember(const char* path,const void* bytes,unsigned size) {
        if(!size || size>=16384) return;
        auto b=std::make_shared<blob>(size);
        if(!b->bytes) return;
        std::memcpy(b->bytes,bytes,size);
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!lock || !worker || quitting || files.size()>=entry_limit || demand_used+size>demand_limit) return;
        if(files.emplace(path,item{b,false}).second) {
            demand_used+=size;
            fifo.emplace_back(path);
        }
    }
    bool enqueue(const char* path,unsigned size,bool warm) {
        if(!path || !*path || !size || size>max_file) return false;
        {
            std::unique_lock<std::mutex> lock(guard,std::defer_lock);
            if(warm) lock.lock(); else if(!lock.try_lock()) return false;
            if(!worker || quitting || files.size()>=entry_limit || queue.size()>=queue_limit ||
                files.find(path)!=files.end()) return false;
            files.emplace(path,item{{},warm});
            if(warm) queue.push_back({path,size,true});
            else queue.push_front({path,size,false});
        }
        wake.notify_one();
        return true;
    }
    view lookup(const char* path,unsigned size) {
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!lock || quitting) return {};
        const auto it=files.find(path);
        if(it==files.end() || !it->second.data || it->second.data->size!=size) return {};
        return it->second.data;
    }
    void stats(unsigned& bytes,unsigned& pending) {
        std::lock_guard<std::mutex> lock(guard);
        bytes=warm_used+demand_used;
        pending=unsigned(queue.size());
    }
};
}
