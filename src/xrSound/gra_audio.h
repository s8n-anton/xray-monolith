#pragma once
class IReader;
namespace gra_audio {
    void start();
    void shutdown();
    IReader* open(const char* path, bool& cached);
    void close(IReader*& reader, bool cached);
}
