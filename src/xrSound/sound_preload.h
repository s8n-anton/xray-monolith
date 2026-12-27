#pragma once
#include <memory>
class IReader;
namespace sound_preload {
    struct music_stream;
    using music_handle=std::shared_ptr<music_stream>;
    bool copy_music(music_handle&,const char*,const char*,unsigned,unsigned,unsigned,void*,unsigned);
    void release_music(music_handle&);
    IReader* music_reader(const music_handle&);
    struct metadata {
        unsigned channels = 0, bytes = 0, comment_size = 0;
        char comment[24] = {};
    };
    bool get_metadata(const char* path, metadata& out);
    bool copy_pcm(const char* path, unsigned total, unsigned offset, void* dest, unsigned size);
    void prioritize_shot(const char* name);
    void remember_metadata(const char* path,const metadata& value);
    void save_metadata();
    void start();
    void shutdown();
    IReader* open(const char* path, bool& cached);
    void close(IReader*& reader, bool cached);
}
