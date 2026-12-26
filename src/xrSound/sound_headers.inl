#pragma once
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <cstring>

namespace sound_preload {
namespace headers {
// OGH2 appends the archive identity. OGH1 contained only loose files.
constexpr u32 signature = 0x3248474f;
constexpr u32 legacy_signature = 0x3148474f;
constexpr size_t limit = 32768;
struct record {
    char name[256];
    u32 size, modified;
    metadata info;
    u32 vfs, crc, offset, packed;
};
static_assert(sizeof(record)==316 && offsetof(record,vfs)==300, "Change the index version when changing its layout");
using table = std::map<std::string, record, std::less<>>;
static table index_by_path;
static std::mutex guard;
static bool dirty=false, active=false;
static u32 generation=0;

static bool valid(const metadata& info) {
    if (!info.channels && !info.bytes && info.comment_size==u32(-1)) return true; // rejected sample rate
    if ((info.channels!=1 && info.channels!=2) || !info.bytes ||
        info.bytes>0x7fffffffu || info.bytes%(2*info.channels)) return false;
    if (!info.comment_size) return true;
    unsigned version;
    std::memcpy(&version,info.comment,4);
    return (version==1 && info.comment_size==16) || (version==2 && info.comment_size==20) ||
        (version==OGG_COMMENT_VERSION && info.comment_size==24);
}
static void path(string_path& file) {
    FS.update_path(file,"$app_data_root$","cache\\sound_headers_v2.bin");
}
static bool unpack(const void* data,size_t bytes,table& loaded) {
    if (bytes<12 || bytes>12+limit*sizeof(record)) return false;
    u32 head[3];
    std::memcpy(head,data,12);
    const auto* payload=static_cast<const unsigned char*>(data)+12;
    const bool legacy=head[0]==legacy_signature;
    const size_t stride=legacy ? offsetof(record,vfs) : sizeof(record);
    if ((!legacy && head[0]!=signature) || head[1]>limit || bytes!=12+head[1]*stride ||
        head[2]!=(bytes>12 ? crc32(payload,u32(bytes-12)) : 0)) return false;
    for (u32 i=0;i<head[1];++i) {
        record rec{};
        rec.vfs=u32(-1);
        std::memcpy(&rec,payload+i*stride,stride);
        if (!rec.name[0] || rec.name[255] || !rec.size || !valid(rec.info) ||
            (rec.vfs==u32(-1) ? !rec.modified : (!rec.crc || !rec.packed))) return false;
        loaded.emplace(rec.name,rec);
    }
    return true;
}
static void start() {
    string_path file;
    path(file);
    table loaded;
    if (FS.file_length(file)<0) FS.update_path(file,"$app_data_root$","cache\\sound_headers_v1.bin");
    const int size=FS.file_length(file);
    if (size>=12 && size_t(size)<=12+limit*sizeof(record)) {
        if (auto* f=FS.r_open(file)) {
            if (!unpack(f->pointer(),f->length(),loaded)) loaded.clear();
            FS.r_close(f);
        }
    }
    std::lock_guard<std::mutex> lock(guard);
    index_by_path.swap(loaded);
    active=true;
    dirty=false;
}
static bool eligible(const CLocatorAPI::file* f) {
    return f && f->size_real && std::strlen(f->name)<256 &&
        (f->vfs==u32(-1) ? f->modif && f->modif!=u32(-1) : f->crc && f->size_compressed);
}
static bool find(const char* name,metadata& out) {
    const auto* f=FS.exist(name);
    if (!eligible(f)) return false;
    std::lock_guard<std::mutex> lock(guard);
    auto it=index_by_path.find(f->name);
    if (!active || it==index_by_path.end()) return false;
    const auto& rec=it->second;
    if (rec.size!=f->size_real || rec.vfs!=f->vfs ||
        (f->vfs==u32(-1) ? rec.modified!=f->modif :
         rec.crc!=f->crc || rec.offset!=f->ptr || rec.packed!=f->size_compressed)) {
        index_by_path.erase(it);
        ++generation;
        dirty=true;
        return false;
    }
    out=rec.info;
    return true;
}
}
void remember_metadata(const char* name,const metadata& value) {
    if (!headers::valid(value)) return;
    const auto* f=FS.exist(name);
    if (!headers::eligible(f)) return;
    std::lock_guard<std::mutex> lock(headers::guard);
    if (!headers::active || headers::index_by_path.size()>=headers::limit) return;
    headers::record rec{};
    std::memcpy(rec.name,f->name,std::strlen(f->name)+1);
    rec.size=f->size_real;
    rec.modified=f->modif;
    rec.vfs=f->vfs;
    if (f->vfs!=u32(-1)) {
        rec.crc=f->crc;
        rec.offset=f->ptr;
        rec.packed=f->size_compressed;
    }
    rec.info=value;
    headers::index_by_path[rec.name]=rec;
    headers::dirty=true;
    ++headers::generation;
}
void save_metadata() {
    std::vector<headers::record> rows;
    u32 version;
    {
        std::lock_guard<std::mutex> lock(headers::guard);
        if (!headers::dirty) return;
        version=headers::generation;
        rows.reserve(headers::index_by_path.size());
        for (const auto& pair:headers::index_by_path) rows.push_back(pair.second);
    }
    string_path file,tmp;
    headers::path(file);
    xr_sprintf(tmp,"%s.tmp",file);
    if (auto* w=FS.w_open_ex(tmp)) {
        const u32 bytes=u32(rows.size()*sizeof(headers::record));
        w->w_u32(headers::signature);
        w->w_u32(u32(rows.size()));
        w->w_u32(bytes ? crc32(rows.data(),bytes) : 0);
        if (bytes) w->w(rows.data(),bytes);
        FS.w_close(w);
        FS.file_rename(tmp,file);
        std::lock_guard<std::mutex> lock(headers::guard);
        if (version==headers::generation) headers::dirty=false;
    }
}
}
