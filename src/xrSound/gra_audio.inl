#include "gra_audio.h"
#include "gra_audio_store.h"

namespace gra_audio {
static store bank;
struct memory_reader final : IReader {
    view owner;
    explicit memory_reader(const view& data_ref)
        : IReader(data_ref->bytes,int(data_ref->size)),owner(data_ref) {}
};

void start() {
    if(!bank.start()) {
        Msg("! [gra_sound] Loader unavailable, using normal file access");
        return;
    }
    if(!FS.path_exist("$game_sounds$")) return;
    // Snapshot only loose X-Ray assets. Leave DB archives and level overrides to FS.
    unsigned queued=0,bytes=0;
    for(const char* folder : {"footstep_according_moving_mode\\","eft_jump_sound\\","material\\",
        "device\\","actor\\","gear-rustle\\","ambient\\soundscape\\wind\\","interface\\",
        "monsters\\","gra_ds\\weapons\\_shared\\stereo\\reflectors\\"}) {
        string_path root;
        FS.update_path(root,"$game_sounds$",folder);
        FS_FileSet list;
        FS.file_list(list,root,FS_ListFiles,"*.ogg");
        for(const auto& file:list) {
            if(file.attrib & FS_File::flVFS || file.size<=0 || file.size>2*MiB ||
               unsigned(file.size)>warm_limit-bytes || queued>=queue_limit-128 ||
               std::strlen(root)+file.name.size()>=sizeof(string_path)) continue;
            string_path full;
            strconcat(sizeof(full),full,root,file.name.c_str());
            const auto* desc=FS.exist(full);
            if(!desc || desc->vfs!=u32(-1) || desc->size_real!=unsigned(file.size)) continue;
            if(bank.enqueue(desc->name,desc->size_real,true)) {
                ++queued;
                bytes+=desc->size_real;
            }
        }
    }
    Msg("* [gra_sound] Preloading %u loose OGGs (%u MiB)",queued,bytes/MiB);
}


void shutdown() { bank.stop(); }

IReader* open(const char* path,bool& cached) {
    cached=false;
    const auto* desc=FS.exist(path);
    const bool loose=desc && desc->vfs==u32(-1) && desc->size_real && desc->size_real<=max_file;
    const unsigned size=loose ? desc->size_real : 0;
    if(loose) {
        auto bytes=bank.lookup(desc->name,desc->size_real);
        if(bytes) {
            cached=true;
            return xr_new<memory_reader>(bytes);
        }
    }
    IReader* reader=FS.r_open(path);
    if(loose && reader && unsigned(reader->length())==size) {
        if(reader->length()<16384) bank.remember(path,reader->pointer(),reader->length());
        else bank.enqueue(path,reader->length(),false);
    }
    return reader;
}

void close(IReader*& reader,bool cached) {
    if(cached) {
        auto* mem=static_cast<memory_reader*>(reader);
        xr_delete(mem);
        reader=nullptr;
    } else FS.r_close(reader);
}
}
