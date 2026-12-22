#pragma once
#include "sound_preload.h"
#include <windows.h>
#include <process.h>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <deque>
#include <list>
#include <cstring>

namespace sound_preload {
constexpr unsigned MiB=1024u*1024u;
constexpr unsigned max_file=24*MiB, warm_limit=704*MiB, demand_limit=128*MiB;
constexpr size_t entry_limit=12288, queue_limit=11264;

constexpr unsigned pcm_limit=192*MiB;
constexpr unsigned pcm_file_limit=8*MiB;
struct blob {
    metadata info;
    unsigned size;
    void* bytes;
    explicit blob(unsigned n): size(n),bytes(HeapAlloc(GetProcessHeap(),0,n)) {}
    ~blob() { if (bytes) HeapFree(GetProcessHeap(),0,bytes); }
    blob(const blob&)=delete;
};
using view=std::shared_ptr<const blob>;
// Inspect immutable OGG data on the loader, without touching X-Ray or OpenAL.
static void inspect(blob& data);
static view decode(const blob& data);
struct job {
    std::string path;
    unsigned size;
    bool warm;
    bool prepare_pcm = false;
};

// Private immutable compressed bytes. Only the loader touches the OS in this class.
// The caller resolves the effective loose filename through X-Ray before queueing.
class store {
    struct item { view data; bool warm; view pcm; bool queued=false;
        std::list<std::string>::iterator position;
        bool failed=false; };
    std::map<std::string,item,std::less<>> files;
    std::deque<job> queue;
    std::deque<std::string> fifo;
    std::deque<std::string> decode_queue;
    std::list<std::string> pcm_lru;
    unsigned pcm_used=0;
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
        if(b && j.warm) inspect(*b);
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
                wake.wait(lock,[this]{return quitting || !queue.empty() || !decode_queue.empty();});
                if(quitting) return;
                if(queue.empty()) {
                    auto path=std::move(decode_queue.front());
                    decode_queue.pop_front();
                    auto data=files.at(path).data; // Warm entries cannot be evicted.
                    lock.unlock();
                    auto pcm=decode(*data);
                    lock.lock();
                    files.at(path).queued=false;
                    if(!pcm) files.at(path).failed=true;
                    if(pcm) {
                        while(pcm->size>pcm_limit-pcm_used && !pcm_lru.empty()) {
                            auto& old=files.at(pcm_lru.front()).pcm;
                            pcm_used-=old->size;
                            old.reset();
                            pcm_lru.pop_front();
                        }
                        pcm_lru.push_back(path);
                        files.at(path).position=std::prev(pcm_lru.end());
                        pcm_used+=pcm->size;
                        files.at(path).pcm=std::move(pcm);
                    }
                    continue;
                }
                j=std::move(queue.front()); queue.pop_front();
                if(j.warm ? warm_used+j.size>warm_limit : !make_room(j.size)) {
                    files.erase(j.path); continue;
                }
            }
            auto data=read_file(j);
            std::lock_guard<std::mutex> lock(guard);
            if(quitting) return;
            if(!data) { files.erase(j.path); continue; }
            if(data->info.bytes) {
                if(j.prepare_pcm && data->info.bytes<=pcm_file_limit) {
                    decode_queue.push_back(j.path);
                    files.at(j.path).queued=true;
                }
            }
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
        decode_queue.clear(); pcm_lru.clear(); pcm_used=0;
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
    bool enqueue(const char* path,unsigned size,bool warm,bool prepare_pcm=false) {
        if(!path || !*path || !size || size>max_file) return false;
        {
            std::unique_lock<std::mutex> lock(guard,std::defer_lock);
            if(warm) lock.lock(); else if(!lock.try_lock()) return false;
            if(!worker || quitting || files.size()>=entry_limit || queue.size()>=queue_limit ||
                files.find(path)!=files.end()) return false;
            files.emplace(path,item{{},warm});
            if(warm) queue.push_back({path,size,true,prepare_pcm});
            else queue.push_front({path,size,false});
        }
        wake.notify_one();
        return true;
    }
    view lookup(const char* path,unsigned size,bool pcm=false,bool request_decode=false) {
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!lock || quitting) return {};
        const auto it=files.find(path);
        if(it==files.end()) return {};
        auto& entry=it->second;
        if(!entry.data) return {};
        if(entry.data->size!=size) return {};
        if(entry.pcm && request_decode)
            pcm_lru.splice(pcm_lru.end(),pcm_lru,entry.position);
        if(request_decode && !entry.pcm) {
            if(entry.warm && entry.data->info.bytes && !entry.failed &&
               entry.data->info.bytes<=pcm_file_limit && !entry.queued && decode_queue.size()<queue_limit) {
                entry.queued=true;
                decode_queue.push_front(it->first);
                wake.notify_one();
            }
        }
        return pcm ? entry.pcm : entry.data;
    }

};
}
