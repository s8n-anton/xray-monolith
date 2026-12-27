// Included inside sound_preload after memory_reader. One background decoder
// serves at most two active tracks (including crossfades). No OpenAL or VFS
// calls on the decoder thread. Only the sound target owns the playback cursor.
struct music_stream {
    static constexpr unsigned block=128*1024, count=5;
    view ogg;
    std::string name;
    unsigned total, stride;
    std::atomic<unsigned> wanted{0};
    std::atomic<bool> retired{false};
    std::mutex guard;
    struct page { unsigned number=~0u; view data; };
    page pages[count];
    // Accessed exclusively by the background worker.
    std::unique_ptr<packet_reader> decoder;
    bool failed=false;

    music_stream(view data,const char* label,unsigned bytes,unsigned channels):
        ogg(std::move(data)),name(label),total(bytes),stride(2*channels) {}

    bool copy(unsigned offset,void* dest,unsigned bytes) {
        if (!bytes || bytes>block || offset>total || bytes>total-offset) return false;
        const unsigned n=offset/block, at=offset%block;
        const unsigned first=(std::min)(bytes,block-at);
        view a,b;
        {
            std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
            if (!lock) return false;
            const auto& one=pages[n%count];
            if (one.number!=n) return false;
            a=one.data;
            if (bytes>first) {
                const auto& two=pages[(n+1)%count];
                if (two.number!=n+1) return false;
                b=two.data;
            }
        }
        std::memcpy(dest,static_cast<const char*>(a->bytes)+at,first);
        if (b) std::memcpy(static_cast<char*>(dest)+first,b->bytes,bytes-first);
        return true;
    }

    bool advance() {
        if (failed || retired.load()) return false;
        const unsigned base=wanted.load()/block;
        unsigned n=base;
        {
            std::lock_guard<std::mutex> lock(guard);
            while (n<base+count && pages[n%count].number==n) ++n;
        }
        if (n==base+count || n>(total-1)/block) return false;
        const unsigned start=n*block;
        if (!decoder) {
            decoder=std::make_unique<packet_reader>(*ogg);
            auto* info=decoder->opened ? ov_info(&decoder->file,0) : nullptr;
            if (!info || ov_streams(&decoder->file)!=1 || info->rate!=44100 ||
                2*info->channels!=int(stride) || ov_pcm_total(&decoder->file,-1)!=total/stride) {
                failed=true;
                return false;
            }
        }
        auto* file=&decoder->file;
        if (ov_pcm_tell(file)!=start/stride && ov_pcm_seek(file,start/stride)!=0) {
            failed=true;
            return false;
        }
        auto data=std::make_shared<blob>((std::min)(block,total-start));
        if (!data->bytes) { failed=true; return false; }
        for (unsigned pos=0;pos<data->size;) {
            if (retired.load()) return false;
            int section=0;
            const long got=ov_read(file,static_cast<char*>(data->bytes)+pos,int(data->size-pos),0,2,1,&section);
            if (got<=0 || section!=0) { failed=true; return false; }
            pos+=unsigned(got);
        }
        std::lock_guard<std::mutex> lock(guard);
        pages[n%count]={n,std::move(data)};
        return true;
    }
};

class music_worker {
    std::mutex guard;
    std::condition_variable signal;
    std::weak_ptr<music_stream> tracks[2];
    HANDLE thread=nullptr;
    bool stopping=false;
    std::atomic<bool> pending{false};
    static unsigned __stdcall run(void* self) {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        static_cast<music_worker*>(self)->loop();
        return 0;
    }
    void loop() {
        for (;;) {
            std::shared_ptr<music_stream> pair[2];
            {
                std::unique_lock<std::mutex> lock(guard);
                signal.wait_for(lock,std::chrono::milliseconds(100),[this]{return stopping || pending.load();});
                if (stopping) return;
                pending=false;
                for (int i=0;i<2;++i) pair[i]=tracks[i].lock();
            }
            bool more=false;
            for (auto& t:pair) if (t && t->advance()) more=true;
            if (more) pending=true;
        }
    }
public:
    void wake() { pending=true; signal.notify_one(); }
    void start() {
        std::lock_guard<std::mutex> lock(guard);
        if (thread) return;
        stopping=false;
        thread=reinterpret_cast<HANDLE>(_beginthreadex(nullptr,0,run,this,0,nullptr));
    }
    void stop() {
        {
            std::lock_guard<std::mutex> lock(guard);
            if (!thread) return;
            stopping=true;
            for (auto& w:tracks) {
                if (auto t=w.lock()) t->retired=true;
                w.reset();
            }
        }
        wake();
        WaitForSingleObject(thread,INFINITE);
        CloseHandle(thread);
        thread=nullptr;
    }
    ~music_worker() { stop(); }
    bool add(const std::shared_ptr<music_stream>& t) {
        std::unique_lock<std::mutex> lock(guard,std::try_to_lock);
        if (!lock || !thread || stopping) return false;
        for (auto& w:tracks) if (w.expired()) { w=t; return true; }
        return false;
    }
};
static music_worker music;

void release_music(music_handle& stream) {
    if (stream) stream->retired=true;
    stream.reset();
}

IReader* music_reader(const music_handle& stream) {
    return stream && !stream->retired.load() ? xr_new<memory_reader>(stream->ogg) : nullptr;
}

bool copy_music(music_handle& stream,const char* path,const char* name,unsigned total,
    unsigned channels,unsigned offset,void* dest,unsigned size) {
    if (!name || _strnicmp(name,"music\\",6) || total<=pcm_file_limit ||
        (channels!=1 && channels!=2) || total%(2*channels) || offset>=total) {
        if (stream) release_music(stream);
        return false;
    }
    if (stream && (stream->retired.load() || stream->name!=name || stream->total!=total))
        release_music(stream);
    if (!stream) {
        const auto* f=FS.exist(path);
        if (!f || f->vfs!=u32(-1) || !f->size_real || f->size_real>max_file) return false;
        miss why=miss::none;
        auto bytes=bank.lookup(f->name,f->size_real,false,false,&why);
        if (!bytes) {
            if (why==miss::absent) bank.enqueue(f->name,f->size_real,false);
            return false;
        }
        MEMORYSTATUSEX ram{};
        ram.dwLength=sizeof(ram);
        if (!GlobalMemoryStatusEx(&ram) || ram.ullAvailPhys<1024ull*MiB) return false;
        auto next=std::make_shared<music_stream>(bytes,name,total,channels);
        next->wanted=offset;
        if (!music.add(next)) return false;
        stream=std::move(next);
        music.wake();
    }
    if (stream->wanted.exchange(offset)/music_stream::block!=offset/music_stream::block) music.wake();
    return stream->copy(offset,dest,size);
}
