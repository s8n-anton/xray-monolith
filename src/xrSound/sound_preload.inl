#include <chrono>
#include "sound_preload.h"
#include "sound_preload_store.h"
#include "sound_headers.inl"

namespace sound_preload {
static store bank;
struct cached_voice {
    view data;
    unsigned archive,crc,offset,packed;
    bool matches(const CLocatorAPI::file& file) const {
        return file.vfs==archive && file.crc==crc && file.ptr==offset &&
            file.size_compressed==packed && file.size_real==data->size;
    }
};
using voice_map=std::map<std::string,cached_voice,std::less<>>;
static voice_map voice_cache;
static std::mutex voice_lock;
static int combat_voice_rank(const char* name) {
    if (std::strstr(name,"\\fight\\death\\") || std::strstr(name,"\\fight\\hit\\")) return 0;
    if (std::strstr(name,"\\fight\\enemy\\")) return 1;
    if (std::strstr(name,"\\fight\\attack\\") || std::strstr(name,"\\fight\\backup\\")) return 2;
    return -1;
}
static view cached_combat_voice(const CLocatorAPI::file* f) {
    if (!f || f->vfs==u32(-1) || !f->crc || combat_voice_rank(f->name)<0) return {};
    std::lock_guard<std::mutex> guard(voice_lock);
    auto it=voice_cache.find(f->name);
    return it!=voice_cache.end() && it->second.matches(*f) ? it->second.data : view{};
}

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
    if(!data || !data->info.bytes)
        return headers::find(path,out);
    out=data->info;
    return true;
}

bool copy_pcm(const char* path,unsigned total,unsigned offset,void* dest,unsigned size) {
    if(offset>total || size>total-offset) return false;
    const auto* desc=FS.exist(path);
    miss why=miss::absent;
    view pcm;
    if(desc && desc->vfs==u32(-1))
        pcm=bank.lookup(desc->name,desc->size_real,true,true,&why);
    if(!pcm || pcm->size!=total) {
        return false;
    }
    std::memcpy(dest,static_cast<const char*>(pcm->bytes)+offset,size);
    return true;
}

// Resolve via the VFS index only. The loader handles any missing loose shot data.
void prioritize_shot(const char* name) {
    if(!name || !*name) return;
    string_path relative,full;
    if(std::strlen(name)+5>sizeof(relative)) return;
    strconcat(sizeof(relative),relative,name,".ogg");
    if(FS.exist("$level$",relative)) return;
    FS.update_path(full,"$game_sounds$",relative);
    const auto* desc=FS.exist(full);
    if(desc && desc->vfs==u32(-1)) {
        miss why=miss::none;
        bank.lookup(desc->name,desc->size_real,true,true,&why);
        if(why==miss::absent && desc->size_real<=2*MiB)
            bank.enqueue(desc->name,desc->size_real,false,true);
    }
}

struct memory_reader final : IReader {
    view owner;
    explicit memory_reader(const view& data_ref)
        : IReader(data_ref->bytes,int(data_ref->size)),owner(data_ref) {}
};

#include "music_stream.inl"

void start() {
    headers::start();
    if(!bank.start()) {
        Msg("! [sound_preload] Loader unavailable, using normal file access");
        return;
    }
    music.start();
    if(!FS.path_exist("$game_sounds$")) return;
    // Read DB voices only on the loading thread. Retain OGG bytes, not PCM.
    MEMORYSTATUSEX ram{};
    ram.dwLength=sizeof(ram);
    const auto GiB=1024ull*MiB;
    const bool memoryOk=GlobalMemoryStatusEx(&ram) && ram.ullAvailPhys>=6*GiB;
    const unsigned voiceLimit=memoryOk ?
        (ram.ullAvailPhys>=10*GiB ? 4096u : 1024u) : 0u;
    unsigned inspected=0, voiceBytes=0;
    bool stopVoices=false;
    unsigned queued=0,bytes=0;
    // Prime small sets. Large collections request PCM when a source is loaded or played.
    struct group { const char* folder; bool pcm; };
    const group folders[]={
        {"gra_ds\\whine\\", true},
        {"gra_ds\\weapons\\_cracks\\", true},
        {"gra_ds\\weapons\\_bass\\", true},
        {"under_fire\\", true},
        {"weapons\\_cracks\\", true},
        {"weapons\\_bass\\", true},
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
    voice_map voices_ready;
    unsigned voiceResident=0, looseVoices=0;
    unsigned combatFiles=0, combatBytes=0;
    for(const auto& entry : folders) {
        const bool combat=&entry < folders+6;
        const char* folder=entry.folder;
        string_path root;
        FS.update_path(root,"$game_sounds$",folder);
        FS_FileSet list;
        FS.file_list(list,root,FS_ListFiles,"*.ogg");
        const bool voices=!std::strcmp(folder,"characters_voice\\human\\");
        const auto started=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (voices && voiceLimit) {
            const unsigned cap=ram.ullAvailPhys>=10*GiB ? 24*MiB : 12*MiB;
            bool stop=false;
            for (int rank=0;rank<3 && !stop;++rank) for (const auto& file:list) {
                if (file.size<=0 || file.size>256*1024 || combat_voice_rank(file.name.c_str())!=rank) continue;
                if (voiceResident>=cap || voices_ready.size()+looseVoices>=1024 ||
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()-started>600000000LL ||
                    (!((voices_ready.size()+looseVoices)%64) &&
                    (!GlobalMemoryStatusEx(&ram) || ram.ullAvailPhys<4*GiB))) {stop=true;break;}
                if (file.size>cap-voiceResident || file.size>warm_limit-bytes ||
                    std::strlen(root)+file.name.size()>=sizeof(string_path)) continue;
                string_path path;
                strconcat(sizeof(path),path,root,file.name.c_str());
                const auto* entryFile=FS.exist(path);
                if (!entryFile || entryFile->size_real!=unsigned(file.size)) continue;
                if (entryFile->vfs==u32(-1)) {
                    if (queued<queue_limit-128 && bank.enqueue(entryFile->name,file.size,true,false)) {
                        ++looseVoices; ++queued; bytes+=file.size; voiceResident+=file.size;
                    }
                    continue;
                }
                if (!headers::eligible(entryFile)) continue;
                const std::string voiceKey(entryFile->name);
                cached_voice entry{view{},entryFile->vfs,entryFile->crc,entryFile->ptr,entryFile->size_compressed};
                auto voice=std::make_shared<blob>(unsigned(file.size));
                if (!voice->bytes) {stop=true;break;}
                auto* reader=FS.r_open(path);
                if (!reader) continue;
                bool valid=reader->length()==int(file.size);
                if (valid) std::memcpy(voice->bytes,reader->pointer(),voice->size);
                FS.r_close(reader);
                if (!valid) continue;
                metadata cached{};
                if (!headers::find(path,cached)) {
                    inspect(*voice);
                    if (voice->info.bytes) remember_metadata(path,voice->info);
                }
                entry.data=std::move(voice);
                if (voices_ready.emplace(voiceKey,std::move(entry)).second) {
                    bytes+=file.size;
                    voiceResident+=file.size;
                }
            }
        }
        for(const auto& file:list) {
            if (voices && (file.attrib & FS_File::flVFS) && !stopVoices && inspected<voiceLimit &&
                file.size>0 && file.size<=512*1024 && std::strlen(root)+file.name.size()<sizeof(string_path)) {
                if (std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()-started>1000000000LL || voiceBytes>=256*MiB ||
                    (!(inspected%128) && (!GlobalMemoryStatusEx(&ram) || ram.ullAvailPhys<4*GiB))) {
                    stopVoices=true;
                    continue;
                }
                string_path path;
                strconcat(sizeof(path),path,root,file.name.c_str());
                const auto* entryFile=FS.exist(path);
                if (!headers::eligible(entryFile) || entryFile->vfs==u32(-1) || entryFile->size_real!=file.size) continue;
                metadata cached{};
                if (headers::find(path,cached)) continue;
                ++inspected;
                if (auto* reader=FS.r_open(path)) {
                    blob voice(unsigned(file.size));
                    if (voice.bytes && reader->length()==int(file.size)) {
                        std::memcpy(voice.bytes,reader->pointer(),voice.size);
                        voiceBytes+=voice.size;
                        inspect(voice);
                        if (voice.info.bytes) remember_metadata(path,voice.info);
                    }
                    FS.r_close(reader);
                }
                continue;
            }
            if(file.attrib & FS_File::flVFS || file.size<=0 || file.size>2*MiB ||
               unsigned(file.size)>warm_limit-bytes || queued>=queue_limit-128 ||
               std::strlen(root)+file.name.size()>=sizeof(string_path)) continue;
            string_path full;
            strconcat(sizeof(full),full,root,file.name.c_str());
            const auto* desc=FS.exist(full);
            if(!desc || desc->vfs!=u32(-1) || desc->size_real!=unsigned(file.size)) continue;
            if(combat && (combatFiles>=512 || combatBytes+file.size>24*MiB)) continue;
            if(bank.enqueue(desc->name,desc->size_real,true,entry.pcm)) {
                if(combat){++combatFiles;combatBytes+=file.size;}
                ++queued;
                bytes+=desc->size_real;
            }
        }
    }
    { std::lock_guard<std::mutex> guard(voice_lock); voice_cache.swap(voices_ready); }
}


void shutdown() {
    music.stop();
    bank.stop();
    voice_map retired_voices;
    { std::lock_guard<std::mutex> guard(voice_lock); retired_voices.swap(voice_cache); }
    save_metadata();
    headers::table retired;
    std::lock_guard<std::mutex> lock(headers::guard);
    headers::active=false;
    headers::index_by_path.swap(retired);
}

IReader* open(const char* path, bool& cached) {
    cached=false;
    const auto* desc=FS.exist(path);
    if (auto bytes=cached_combat_voice(desc)) {
        cached=true;
        return xr_new<memory_reader>(bytes);
    }
    const bool loose=desc && desc->vfs==u32(-1) && desc->size_real && desc->size_real<=max_file;
    const unsigned size=loose ? desc->size_real : 0;
    const std::string resolved=loose ? desc->name : "";
    if(loose) {
        auto bytes=bank.lookup(desc->name,desc->size_real);
        if(bytes) {
            cached=true;
            return xr_new<memory_reader>(bytes);
        }
    }
    IReader* reader=FS.r_open(path);
    if(loose && reader && unsigned(reader->length())==size) {
        if(reader->length()<16384) bank.remember(resolved.c_str(),reader->pointer(),reader->length());
        else bank.enqueue(resolved.c_str(),reader->length(),false);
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
