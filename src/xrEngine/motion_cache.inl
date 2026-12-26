#include <chrono>
#pragma once
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace motion_cache {
constexpr size_t capacity = 24 * 1024 * 1024;
constexpr size_t max_file = 512 * 1024;
constexpr size_t max_entries = 2048;
constexpr size_t max_learned = 128;
using bytes = std::vector<u8>;
using view = std::shared_ptr<const bytes>;
struct entry {
    u32 vfs, crc, offset, modified;
    view data;
    std::list<std::string>::iterator pos;
};
struct store {
    std::mutex guard;
    std::map<std::string, entry, std::less<>> files;
    std::list<std::string> lru;
    std::vector<std::string> learned;
    size_t used = 0;
    bool dirty = false;
};
static store bank;

static bool valid(const std::string& name) {
    return name.size() > 4 && name.size() < sizeof(string_path)/2 &&
        name.compare(name.size()-4,4,".anm")==0 &&
        name.find("..")==std::string::npos && name.find_first_of(":/\r\n")==std::string::npos &&
        name.front()!='\\' && name.find('\0')==std::string::npos;
}
static void erase(decltype(bank.files)::iterator it) {
    bank.used -= it->second.data->size();
    bank.lru.erase(it->second.pos);
    bank.files.erase(it);
}
static view fetch(LPCSTR path, bool warming=false) {
    const auto* file=FS.exist(path);
    if (!file || !file->size_real || file->size_real>max_file) return {};
    const auto id=*file;
    const std::string key=id.name;
    if (key.size()<4 || key.compare(key.size()-4,4,".anm")!=0) return {};
    {
        std::lock_guard<std::mutex> lock(bank.guard);
        auto it=bank.files.find(key);
        if (it!=bank.files.end()) {
            const auto& e=it->second;
            if (e.vfs==id.vfs && e.crc==id.crc && e.offset==id.ptr &&
                e.modified==id.modif && e.data->size()==id.size_real) {
                bank.lru.splice(bank.lru.end(),bank.lru,e.pos);
                return e.data;
            }
            erase(it);
        }
    }
    const auto start=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    IReader* reader=FS.r_open(path);
    if (!reader) return {};
    if (unsigned(reader->length())!=id.size_real) {
        FS.r_close(reader);
        return {};
    }
    auto data=std::make_shared<bytes>(id.size_real);
    reader->r(data->data(),id.size_real);
    FS.r_close(reader);
    std::string relative;
    if (!warming && std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()-start>=4000000) {
        string_path root;
        FS.update_path(root,"$game_anims$","");
        if (*root && !key.compare(0,std::strlen(root),root)) relative=key.substr(std::strlen(root));
    }
    std::lock_guard<std::mutex> lock(bank.guard);
    if (bank.files.find(key)!=bank.files.end()) return data;
    while (bank.used+data->size()>capacity || bank.files.size()>=max_entries)
        erase(bank.files.find(bank.lru.front()));
    bank.lru.push_back(key);
    bank.files.emplace(key,entry{id.vfs,id.crc,id.ptr,id.modif,data,std::prev(bank.lru.end())});
    bank.used+=data->size();
    if (valid(relative) && std::find(bank.learned.begin(),bank.learned.end(),relative)==bank.learned.end()) {
        if (bank.learned.size()==max_learned) bank.learned.erase(bank.learned.begin());
        bank.learned.push_back(relative);
        bank.dirty=true;
    }
    return data;
}

static void manifest_path(string_path& path) {
    FS.update_path(path,"$app_data_root$","cache\\motion_warmup.txt");
}
void warm() {
    string_path path,root;
    manifest_path(path);
    FS.update_path(root,"$game_anims$","");
    if (!*root || FS.file_length(path)<=0 || FS.file_length(path)>65536) return;
    IReader* f=FS.r_open(path);
    if (!f) return;
    std::string text(static_cast<const char*>(f->pointer()),f->length());
    FS.r_close(f);
    std::vector<std::string> names;
    for (size_t i=0;i<text.size() && names.size()<max_learned;) {
        auto end=text.find_first_of("\r\n",i);
        auto name=text.substr(i,end-i);
        if (valid(name) && std::strlen(root)+name.size()<sizeof(string_path) &&
            std::find(names.begin(),names.end(),name)==names.end()) names.push_back(name);
        if (end==std::string::npos) break;
        i=end+1;
    }
    {
        std::lock_guard<std::mutex> lock(bank.guard);
        if (bank.learned.empty()) bank.learned=names;
    }
    size_t total=0;
    for (const auto& name:names) {
        if (total+max_file>capacity) break;
        FS.update_path(path,"$game_anims$",name.c_str());
        if (auto data=fetch(path,true)) total+=data->size();
    }
}
void save() {
    std::vector<std::string> names;
    {
        std::lock_guard<std::mutex> lock(bank.guard);
        if (!bank.dirty) return;
        names=bank.learned;
        bank.dirty=false;
    }
    string_path path,temp;
    manifest_path(path);
    xr_sprintf(temp,"%s.tmp",path);
    if (IWriter* f=FS.w_open_ex(temp)) {
        for (const auto& name:names) f->w_string(name.c_str());
        FS.w_close(f);
        FS.file_rename(temp,path);
    }
}
}
