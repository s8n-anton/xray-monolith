#pragma once
#include "sound_preload.h"
#include <windows.h>
#include <process.h>
#include <atomic>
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
enum class miss { none, busy, absent, loading, unsupported, oversize, pending, submitted, full };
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
    std::shared_ptr<blob> snapshot;
    bool urgent = false;
};

// Private immutable compressed bytes. Only the loader touches the OS in this class.
// The caller resolves the effective loose filename through X-Ray before queueing.
class store {
    struct item { view data; bool warm; view pcm; bool queued=false;
        std::list<std::string>::iterator position;
        std::list<job>::iterator read_pos;
        std::list<std::string>::iterator decode_pos;
        bool reading=false, decoding=false, urgent=false;
        bool failed=false; };
    std::map<std::string,item,std::less<>> files;
    std::list<job> queue;
    std::deque<std::string> fifo;
    std::list<std::string> decode_queue;
    unsigned snapshot_bytes=0;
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
        if(b) inspect(*b);
        return b;
    }
    // Eviction runs only on the loader. Never remove the storage of a live reader.
    bool make_room(unsigned n) {
        size_t attempts=fifo.size();
        while(demand_used+n>demand_limit && attempts--) {
            auto f=files.find(fifo.front());
            if(f!=files.end() && f->second.data && !f->second.warm) {
                if(!f->second.queued && f->second.data.use_count()==1) {
                    auto& old=f->second;
                    if(old.pcm) {
                        pcm_used-=old.pcm->size;
                        pcm_lru.erase(old.position);
                    }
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
        unsigned decode_streak=0, read_streak=0;
        for(;;) {
            job j;
            {
                std::unique_lock<std::mutex> lock(guard);
                wake.wait(lock,[this]{return quitting || !queue.empty() || !decode_queue.empty();});
                if(quitting) return;
                // Alternate background work. Requested PCM may pass bulk reads, but never starve I/O.
                if(queue.empty() || (!decode_queue.empty() && decode_streak<4 &&
                    (read_streak>=4 || (files.at(decode_queue.front()).urgent && !queue.front().urgent)))) {
                    ++decode_streak;
                    read_streak=0;
                    auto path=std::move(decode_queue.front());
                    decode_queue.pop_front();
                    auto& source=files.at(path);
                    source.decoding=true;
                    auto data=source.data; // Queued demand entries are pinned until publication.
                    lock.unlock();
                    auto pcm=decode(*data);
                    lock.lock();
                    source.queued=source.decoding=source.urgent=false;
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
                decode_streak=0;
                ++read_streak;
                j=std::move(queue.front()); queue.pop_front();
                files.at(j.path).reading=true;
                if(j.snapshot) snapshot_bytes-=j.size;
                if(j.warm ? warm_used+j.size>warm_limit : !make_room(j.size)) {
                    files.erase(j.path); continue;
                }
            }
            view data;
            if(j.snapshot) {
                inspect(*j.snapshot);
                data=std::move(j.snapshot);
            } else data=read_file(j);
            std::lock_guard<std::mutex> lock(guard);
            if(quitting) return;
            if(!data) { files.erase(j.path); continue; }
            auto& target=files.at(j.path);
            target.reading=false;
            if(data->info.bytes) {
                if((j.prepare_pcm || target.urgent) && data->info.bytes<=pcm_file_limit && decode_queue.size()<queue_limit) {
                    target.decode_pos=decode_queue.insert(target.urgent ? decode_queue.begin() : decode_queue.end(),j.path);
                    target.queued=true;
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
        queue.clear(); snapshot_bytes=0; files.clear(); fifo.clear(); warm_used=demand_used=0;
    }
    ~store() { stop(); }
    // Small loose files were fully read by CFileReader already.
    void remember(const char* path,const void* bytes,unsigned size) {
        if(!size || size>=16384) return;
        auto b=std::make_shared<blob>(size);
        if(!b->bytes) return;
        std::memcpy(b->bytes,bytes,size);
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!lock || !worker || quitting || files.size()>=entry_limit || queue.size()>=queue_limit ||
           snapshot_bytes+size>4*MiB) return;
        auto inserted=files.emplace(path,item{{},false});
        if(!inserted.second) return;
        snapshot_bytes+=size;
        auto& pending=inserted.first->second;
        pending.urgent=true;
        pending.read_pos=queue.insert(queue.begin(),job{path,size,false,true,std::move(b),true});
        wake.notify_one();
    }
    bool enqueue(const char* path,unsigned size,bool warm,bool prepare_pcm=false) {
        if(!path || !*path || !size || size>max_file) return false;
        {
            std::unique_lock<std::mutex> lock(guard,std::defer_lock);
            if(warm) lock.lock(); else if(!lock.try_lock()) return false;
            if(!worker || quitting || files.size()>=entry_limit || queue.size()>=queue_limit ||
                files.find(path)!=files.end()) return false;
            auto& pending=files.emplace(path,item{{},warm}).first->second;
            pending.urgent=!warm;
            pending.read_pos=queue.insert(warm ? queue.end() : queue.begin(),
                job{path,size,warm,prepare_pcm || !warm,{},!warm});
        }
        wake.notify_one();
        return true;
    }
    view lookup(const char* path,unsigned size,bool pcm=false,bool request_decode=false,miss* reason=nullptr) {
        const auto reject=[reason](miss why)->view {
            if(reason) *reason=why;
            return {};
        };
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if(!lock || quitting) return reject(miss::busy);
        const auto it=files.find(path);
        if(it==files.end()) return reject(miss::absent);
        auto& entry=it->second;
        if(!entry.data) {
            if(request_decode && !entry.urgent) {
                entry.urgent=true;
                if(!entry.reading) {
                    entry.read_pos->urgent=true;
                    queue.splice(queue.begin(),queue,entry.read_pos);
                }
            }
            return reject(miss::loading);
        }
        if(entry.data->size!=size) return reject(miss::absent);
        if(entry.pcm && request_decode)
            pcm_lru.splice(pcm_lru.end(),pcm_lru,entry.position);
        if(request_decode && !entry.pcm) {
            miss why;
            if(!entry.data->info.bytes || entry.failed) why=miss::unsupported;
            else if(entry.data->info.bytes>pcm_file_limit) why=miss::oversize;
            else if(entry.queued) {
                if(!entry.decoding && !entry.urgent) {
                    entry.urgent=true;
                    decode_queue.splice(decode_queue.begin(),decode_queue,entry.decode_pos);
                }
                why=miss::pending;
            }
            else if(decode_queue.size()>=queue_limit) why=miss::full;
            else {
                entry.queued=true;
                entry.urgent=true;
                entry.decode_pos=decode_queue.insert(decode_queue.begin(),it->first);
                wake.notify_one();
                why=miss::submitted;
            }
            if(pcm) return reject(why);
        }
        return pcm ? entry.pcm : entry.data;
    }
};
}
