#include "sound_preload.h"
#include "sound_preload_store.h"

namespace sound_preload {
static store bank;

struct packet_reader {
    const blob& data;
    unsigned pos=0;
    static size_t read(void* dst,size_t size,size_t count,void* ptr) {
        auto& r=*static_cast<packet_reader*>(ptr);
        if(!size) return 0;
        const size_t available=(r.data.size-r.pos)/size;
        if(count>available) count=available;
        if(count) std::memcpy(dst,static_cast<const char*>(r.data.bytes)+r.pos,count*size);
        r.pos+=unsigned(count*size);
        return count;
    }
    static int seek(void* ptr,ogg_int64_t offset,int origin) {
        auto& r=*static_cast<packet_reader*>(ptr);
        ogg_int64_t base=origin==SEEK_SET ? 0 : origin==SEEK_CUR ? r.pos : r.data.size;
        if(offset < -base || offset > r.data.size-base) return -1;
        r.pos=unsigned(base+offset);
        return 0;
    }
    static long tell(void* ptr) { return long(static_cast<packet_reader*>(ptr)->pos); }
    OggVorbis_File file{};
    bool opened=false;
    explicit packet_reader(const blob& b):data(b) {
        ov_callbacks cb={read,seek,nullptr,tell};
        opened=ov_open_callbacks(this,&file,nullptr,0,cb)==0;
    }
    ~packet_reader() { if(opened) ov_clear(&file); }
};

static void inspect(blob& data) {
    packet_reader r(data);
    if(!r.opened || ov_streams(&r.file)!=1) return;
    auto* info=ov_info(&r.file,0);
    auto* comment=ov_comment(&r.file,0);
    if(!info || info->rate!=44100 || (info->channels!=1 && info->channels!=2) || !comment) return;
    const auto frames=ov_pcm_total(&r.file,-1);
    if(frames<=0 || frames>0xffffffffLL/(2*info->channels)) return;
    auto& out=data.info;
    if(comment->comments) {
        const auto n=comment->comment_lengths[0];
        if(n<4) return;
        unsigned version;
        std::memcpy(&version,comment->user_comments[0],4);
        const int required=version==1 ? 16 : version==2 ? 20 : version==OGG_COMMENT_VERSION ? 24 : 0;
        if(!required || n<required) return;
        out.comment_size=required;
        std::memcpy(out.comment,comment->user_comments[0],required);
    }
    out.channels=info->channels;
    out.bytes=unsigned(frames*2*info->channels);
}

static view decode(const blob& data) {
    packet_reader r(data);
    if(!r.opened) return {};
    auto pcm=std::make_shared<blob>(data.info.bytes);
    if(!pcm->bytes) return {};
    unsigned pos=0;
    while(pos<pcm->size) {
        int section=0;
        const long n=ov_read(&r.file,static_cast<char*>(pcm->bytes)+pos,int(pcm->size-pos),0,2,1,&section);
        if(n<=0 || section!=0) return {};
        pos+=unsigned(n);
    }
    return pcm;
}

static view prepared(const char* path,bool pcm) {
    const auto* desc=FS.exist(path);
    if(!desc || desc->vfs!=u32(-1)) return {};
    return bank.lookup(desc->name,desc->size_real,pcm,true);
}

bool get_metadata(const char* path,metadata& out) {
    auto data=prepared(path,false);
    if(!data || !data->info.bytes) return false;
    out=data->info;
    return true;
}

bool copy_pcm(const char* path,unsigned total,unsigned offset,void* dest,unsigned size) {
    if(offset>total || size>total-offset) return false;
    auto pcm=prepared(path,true);
    if(!pcm || pcm->size!=total) return false;
    std::memcpy(dest,static_cast<const char*>(pcm->bytes)+offset,size);
    return true;
}

// Only queue compressed assets already known to the loader. Never open files here.
void prioritize_shot(const char* name) {
    if(!name || !*name) return;
    string_path relative,full;
    if(std::strlen(name)+5>sizeof(relative)) return;
    strconcat(sizeof(relative),relative,name,".ogg");
    if(FS.exist("$level$",relative)) return;
    FS.update_path(full,"$game_sounds$",relative);
    const auto* desc=FS.exist(full);
    if(desc && desc->vfs==u32(-1)) {
        bank.lookup(desc->name,desc->size_real,true,true);
    }
}

struct memory_reader final : IReader {
    view owner;
    explicit memory_reader(const view& data_ref)
        : IReader(data_ref->bytes,int(data_ref->size)),owner(data_ref) {}
};

void start() {
    if(!bank.start()) {
        Msg("! [sound_preload] Loader unavailable, using normal file access");
        return;
    }
    if(!FS.path_exist("$game_sounds$")) return;
    // Snapshot only loose X-Ray assets. Leave DB archives and level overrides to FS.
    unsigned queued=0,bytes=0;
    // Prime small sets. Large collections request PCM when a source is loaded or played.
    struct group { const char* folder; bool pcm; };
    const group folders[]={
        {"gra_ds\\weapons\\_shared\\mono\\", true},
        {"ambient\\soundscape\\wind\\", false},
        {"footstep_according_moving_mode\\", true},
        {"ads\\", true},
        {"wct\\rattle\\", true},
        {"gra_ds\\weapons\\_gunfire\\mono\\", false},
        {"gra_ds\\weapons\\_gunfire\\stereo\\", false},
        {"ambient\\soundscape\\insects\\", false},
        {"ambient\\soundscape\\foliage\\", false},
        {"eft_jump_sound\\", false},
        {"material\\", false},
        {"device\\", false},
        {"actor\\", false},
        {"gear-rustle\\", false},
        {"interface\\", false},
        {"monsters\\", false},
        {"gra_ds\\weapons\\_shared\\stereo\\reflectors\\", false},
        {"attachments\\", true},
        {"casings\\", true},
        {"gra_ds\\weapons\\_sd\\", false},
        {"gra_ds\\weapons\\_boom\\", false},
        {"characters_voice\\human\\", false},
    };
    for(const auto& entry : folders) {
        const char* folder=entry.folder;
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
            if(bank.enqueue(desc->name,desc->size_real,true,entry.pcm)) {
                ++queued;
                bytes+=desc->size_real;
            }
        }
    }
    Msg("* [sound_preload] Preloading %u loose OGGs (%u MiB)",queued,bytes/MiB);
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
