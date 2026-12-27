#pragma once
#if defined(USE_DX11) && !defined(_EDITOR)
#include <algorithm>
#include <chrono>
#include <atomic>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace texture_history {
constexpr size_t limit=256;
using scores=std::map<std::string,u32>;
inline std::mutex guard;
inline std::atomic<u32> active{0};
inline string_path manifest{};
inline scores costs, optics, submitted;
inline xr_deque<xr_string> live;
inline std::map<std::string,unsigned> seen_pass;
inline unsigned pass=0;
inline thread_local bool in_optic=false;
inline unsigned peak_mb=0;
inline bool aiming=false, observed=false;
inline unsigned sample_frames=0;
inline int baseline_mb=-1;

inline long long clock_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline std::atomic<unsigned> useful{0};
inline bool transient(const std::string& name) {
    for (const char* prefix:{"jdude\\","cinemavfx\\","fx\\","effects\\","particles\\","blood\\"})
        if (name.compare(0,std::char_traits<char>::length(prefix),prefix)==0) return true;
    return false;
}
inline void feedback(LPCSTR name,bool bound) {
    if (!name) return;
    std::lock_guard<std::mutex> lock(guard);
    if (!manifest[0]) return;
    if (!bound) {
        if (submitted.size()<limit) submitted.emplace(name,0);
    } else {
        const auto it=submitted.find(name);
        if (it!=submitted.end() && !it->second) {
            it->second=1;
            ++useful;
        }
    }
}
inline string_path optic_path{};
inline unsigned optic_samples_left=0;
inline std::atomic<u32> generation{0};
inline thread_local bool warming=false;

inline bool valid(const std::string& name) {
    return !name.empty() && name.size()<240 && name.front()!='\\' &&
        name.find_first_of("$:/")==std::string::npos && name.find("..")==std::string::npos &&
        name.compare(0,4,"sky\\")!=0 && name.compare(0,8,"weather\\")!=0 &&
        std::all_of(name.begin(),name.end(),[](unsigned char c){ return c>=32 && c!=127; });
}
inline void observe(u32 level,LPCSTR name,long long elapsed) {
    if (!level || elapsed<4000000 || !name || warming) return;
    std::string key(name);
    if (!valid(key) || transient(key)) return;
    const auto ms=u32((std::min)(elapsed/1000000,10000LL));
    std::lock_guard<std::mutex> lock(guard);
    if (level!=active.load(std::memory_order_relaxed)) return;
    auto it=costs.find(key);
    if (it!=costs.end()) {
        if (it->second<ms) it->second=ms;
        return;
    }
    if (costs.size()>=limit) {
        auto weakest=std::min_element(costs.begin(),costs.end(),
            [](const auto& a,const auto& b){return a.second<b.second;});
        if (weakest->second>=ms) return;
        costs.erase(weakest);
    }
    costs.emplace(std::move(key),ms);
}
// Render thread only. Bound both the per-pass work and persistent list.
inline void start_pass() {
    ++pass;
    optic_samples_left=96;
}
inline void observe_optic(LPCSTR name,unsigned kb,unsigned wait_us=0) {
    if (!optic_samples_left || kb<512 || kb>32768 || !name || *name=='$' || !active.load()) return;
    --optic_samples_left;
    std::string key(name);
    if (!valid(key) || key.compare(0,3,"ui\\")==0 || transient(key)) return;
    // Size breaks ties. A measured CPU wait or reuse across entries matters more.
    const u32 stall=(std::min)(wait_us/4,3000u);
    const u32 rank=64u+(std::min)(512u,kb/16)+stall;
    auto it=optics.find(key);
    const bool repeat=it!=optics.end();
    if (repeat) {
        if (seen_pass[key]==pass && pass) return;
        it->second=(std::min)(10000u,it->second+768u+stall);
    } else {
        if (optics.size()>=64) {
            auto weakest=std::min_element(optics.begin(),optics.end(),
                [](const auto& a,const auto& b){return a.second<b.second;});
            if (weakest->second>=rank) return;
            seen_pass.erase(weakest->first);
            optics.erase(weakest);
        }
        optics.emplace(key,rank);
    }
    seen_pass[key]=pass;
    if ((repeat || wait_us>=1000) && live.size()<16 &&
        std::find(live.begin(),live.end(),name)==live.end())
        live.emplace_back(name);
}
inline scores read_history(LPCSTR path,size_t cap,xr_deque<xr_string>& requests) {
    const int size=FS.file_length(path);
    scores loaded;
    if (size>0 && size<=65536) {
        if (auto* f=FS.r_open(path)) {
            std::string text(static_cast<const char*>(f->pointer()),f->length());
            FS.r_close(f);
            for (size_t i=0;i<text.size() && loaded.size()<cap;) {
                const auto end=text.find_first_of("\r\n",i);
                auto line=text.substr(i,end-i);
                const auto sep=line.find('\t');
                if (sep>0 && sep<=5 && line.find('\0')==std::string::npos &&
                    line.find_first_not_of("0123456789")==sep) {
                    const auto ms=std::atoi(line.c_str());
                    auto key=line.substr(sep+1);
                    if (ms>=4 && ms<=10000 && valid(key) && !transient(key)) loaded.emplace(std::move(key),u32(ms));
                }
                if (end==std::string::npos) break;
                i=end+1;
            }
        }
    }
    std::vector<std::pair<std::string,u32>> ordered(loaded.begin(),loaded.end());
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.second>b.second;});
    for (const auto& e:ordered) requests.emplace_back(e.first.c_str());
    return loaded;
}
inline void begin(u32 level_key,xr_deque<xr_string>& requests,xr_deque<xr_string>* pip=nullptr) {
    string_path relative;
    xr_sprintf(relative,"cache\\texture_warmup_%08x.txt",level_key);
    FS.update_path(manifest,"$app_data_root$",relative);
    auto loaded=read_history(manifest,limit,requests);
    optics.clear();
    optic_samples_left=0;
    seen_pass.clear(); live.clear(); pass=0;
    peak_mb=sample_frames=0; baseline_mb=-1; aiming=observed=false;
    for (auto& pair:loaded) pair.second=(std::max)(4u,pair.second*3/4);
    if (pip) {
        xr_sprintf(relative,"cache\\optic_warmup_%08x.txt",level_key);
        FS.update_path(optic_path,"$app_data_root$",relative);
        optics=read_history(optic_path,64,*pip);
        // Old manifests used raw size as a score. A new measured delay must
        // be able to displace even the largest entries after migration.
        for (auto& pair:optics) pair.second=(std::min)(1024u,(std::max)(4u,pair.second/2));
    }
    std::lock_guard<std::mutex> lock(guard);
    costs.swap(loaded);
    submitted.clear(); useful=0;
    ++generation;
}
inline void enable_learning() {
    if (!active.load(std::memory_order_relaxed)) active.store(generation);
}
inline void save_history(LPCSTR path,const scores& snapshot);
inline void finish() {
    // A level can be closed by unload, the next begin and pool destruction.
    if (!manifest[0]) return;
    scores snapshot;
    {
        std::lock_guard<std::mutex> lock(guard);
        active.store(0);
        // Decay unused speculative loads, retain measured value of real hits.
        for (const auto& item:submitted) {
            auto it=costs.find(item.first);
            if (it==costs.end()) continue;
            if (item.second) it->second=(std::min)(10000u,it->second+it->second/2+4u);
            else if (it->second<12) costs.erase(it);
            else it->second/=3;
        }
        submitted.clear();
        costs.swap(snapshot);
    }
    save_history(manifest,snapshot);
    manifest[0]=0;
    if (optic_path[0]) save_history(optic_path,optics);
    optics.clear();
    optic_path[0]=0;
}
inline void save_history(LPCSTR path,const scores& snapshot) {
    if (!path || !path[0] || (snapshot.empty() && FS.file_length(path)<=0)) return;
    string_path tmp;
    xr_sprintf(tmp,"%s.tmp",path);
    if (auto* w=FS.w_open_ex(tmp)) {
        for (const auto& pair:snapshot) {
            string_path line;
            xr_sprintf(line,"%u\t%s",pair.second,pair.first.c_str());
            w->w_string(line);
        }
        FS.w_close(w);
        FS.file_rename(tmp,path);
    }
}
}
#endif
