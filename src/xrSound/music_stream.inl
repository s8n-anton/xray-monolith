// Keep the cached OGG alive for the lifetime of the playing target.
struct music_stream {
    view ogg;
    std::string name;
    unsigned total;
    music_stream(view data,const char* label,unsigned bytes):
        ogg(std::move(data)),name(label),total(bytes) {}
};

void release_music(music_handle& stream) {
    stream.reset();
}

IReader* music_reader(const music_handle& stream) {
    return stream ? xr_new<memory_reader>(stream->ogg) : nullptr;
}

void prepare_music(music_handle& stream,const char* path,const char* name,unsigned total,
    unsigned channels,unsigned offset) {
    if (!name || _strnicmp(name,"music\\",6) || total<=pcm_file_limit ||
        (channels!=1 && channels!=2) || total%(2*channels) || offset>=total) {
        if (stream) release_music(stream);
        return;
    }
    if (stream && (stream->name!=name || stream->total!=total))
        release_music(stream);
    if (!stream) {
        const auto* f=FS.exist(path);
        if (!f || f->vfs!=u32(-1) || !f->size_real || f->size_real>max_file) return;
        miss why=miss::none;
        auto bytes=bank.lookup(f->name,f->size_real,false,false,&why);
        if (!bytes) {
            if (why==miss::absent) bank.enqueue(f->name,f->size_real,false);
            return;
        }
        MEMORYSTATUSEX ram{};
        ram.dwLength=sizeof(ram);
        if (!GlobalMemoryStatusEx(&ram) || ram.ullAvailPhys<1024ull*MiB) return;
        stream=std::make_shared<music_stream>(bytes,name,total);
    }
}
