#pragma once
#if defined(USE_DX11) && !defined(_EDITOR)
#include <algorithm>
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
inline scores costs;
inline string_path manifest{};
inline std::atomic<u32> active{0};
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
    if (!valid(key)) return;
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
inline void begin(u32 level_key,xr_deque<xr_string>& requests) {
    string_path relative;
    xr_sprintf(relative,"cache\\texture_warmup_%08x.txt",level_key);
    FS.update_path(manifest,"$app_data_root$",relative);
    const int size=FS.file_length(manifest);
    scores loaded;
    if (size>0 && size<=65536) {
        if (auto* f=FS.r_open(manifest)) {
            std::string text(static_cast<const char*>(f->pointer()),f->length());
            FS.r_close(f);
            for (size_t i=0;i<text.size() && loaded.size()<limit;) {
                const auto end=text.find_first_of("\r\n",i);
                auto line=text.substr(i,end-i);
                const auto sep=line.find('\t');
                if (sep>0 && sep<=5 && line.find('\0')==std::string::npos &&
                    line.find_first_not_of("0123456789")==sep) {
                    const auto ms=std::atoi(line.c_str());
                    auto key=line.substr(sep+1);
                    if (ms>=4 && ms<=10000 && valid(key)) loaded.emplace(std::move(key),u32(ms));
                }
                if (end==std::string::npos) break;
                i=end+1;
            }
        }
    }
    std::vector<std::pair<std::string,u32>> ordered(loaded.begin(),loaded.end());
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.second>b.second;});
    for (const auto& e:ordered) requests.emplace_back(e.first.c_str());
    std::lock_guard<std::mutex> lock(guard);
    costs.swap(loaded);
    ++generation;
}
inline void enable_learning() {
    if (!active.load(std::memory_order_relaxed)) active.store(generation);
}
inline void finish() {
    scores snapshot;
    {
        std::lock_guard<std::mutex> lock(guard);
        active.store(0);
        costs.swap(snapshot);
    }
    if (snapshot.empty()) return;
    string_path tmp;
    xr_sprintf(tmp,"%s.tmp",manifest);
    if (auto* w=FS.w_open_ex(tmp)) {
        for (const auto& pair:snapshot) {
            string_path line;
            xr_sprintf(line,"%u\t%s",pair.second,pair.first.c_str());
            w->w_string(line);
        }
        FS.w_close(w);
        FS.file_rename(tmp,manifest);
    }
}
}
#endif
