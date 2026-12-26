#pragma once
namespace warm_io {
struct page_budget {
    size_t remaining=192u*1024*1024;
    void prefetch(const xr_string& key) {
        struct Range { void* base; SIZE_T bytes; };
        using Prefetch=BOOL(WINAPI*)(HANDLE,ULONG_PTR,Range*,ULONG);
        static auto submit=reinterpret_cast<Prefetch>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"PrefetchVirtualMemory"));
        MEMORYSTATUSEX ram{};
        ram.dwLength=sizeof(ram);
        if (!submit || !GlobalMemoryStatusEx(&ram) || ram.ullAvailPhys<4ull*1024*1024*1024) {remaining=0;return;}
        string_path path;
        if (!FS.exist(path,"$game_textures$",key.c_str(),".dds")) return;
        auto* file=FS.exist(path);
        if (!file || file->vfs!=u32(-1) || file->size_real<4*1024*1024 ||
            file->size_real>32*1024*1024 || file->size_real>remaining) return;
        unsigned bytes=file->size_real;
        remaining-=bytes;
        if (auto* reader=FS.r_open(path)) {
            if (reader->length()==int(bytes)) {
                Range block{reader->pointer(),bytes};
                submit(GetCurrentProcess(),1,&block,0);
            }
            FS.r_close(reader);
        }
    }
};
}
