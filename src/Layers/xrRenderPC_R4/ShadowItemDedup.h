#pragma once
#include "../../xrEngine/gra_item_shadow.h"
#include <cstdint>
#include <cstring>
#include <tuple>

// Scratch belongs to the single immediate render owner. Dynamic packet tickets are
// scoped to one unsorted queue. The sort can put either side of the pair first.
namespace gra_item
{
    using id = std::uintptr_t;
    inline int enabled=1;
    inline thread_local unsigned target=4;
    struct target_scope
    {
        unsigned previous = target;
        explicit target_scope(unsigned group) { target = group; }
        ~target_scope() { target = previous; }
    };
    constexpr unsigned max_slots=4096, pool_bytes=2*1024*1024;
    inline unsigned shader_mode(const char* name)
    {
        constexpr char family[]="shadow_direct_model";
        constexpr auto len=sizeof(family)-1;
        if (!name || std::strncmp(name,family,len)) return 0;
        if (!name[len]) return 1;
        const auto* suffix=name+len;
        if (suffix[0]!='_' || suffix[1]<'0' || suffix[1]>'4' || suffix[2]) return 0;
        return 1u+unsigned(suffix[1]-'0');
    }
    struct context
    {
        unsigned ticket;
        id pass, vs, ps, state, textures, constants, object, world;
        unsigned cull;
        unsigned mode;
        auto key() const
        {
            return std::tie(pass,vs,ps,state,textures,constants,object,world,cull,mode);
        }
    };
    inline thread_local const context* packet=nullptr;
    struct geometry
    {
        id parent, visual, vb, ib, decl;
        unsigned mode, stride, count, first, triangles, bones;
        auto key() const { return std::tie(parent,visual,vb,ib,decl,mode,stride,count,first,triangles,bones); }
    };
    struct saved
    {
        unsigned epoch, offset;
        context binding;
        geometry mesh;
        unsigned char world[64], wvp[64];
    };
    struct cache
    {
        unsigned epoch=0, used=0;
        saved slots[max_slots]{};
        unsigned char pool[pool_bytes]{};
        void begin()
        {
            used=0;
            if (!++epoch)
            {
                for (auto& s:slots) s.epoch=0;
                ++epoch;
            }
        }
        // Never publish the saved key until the original indexed draw has returned.
        bool check(const context& ctx, const geometry& g, const void* w, const void* wvp,
            const void* rows, saved*& pending)
        {
            pending=nullptr;
            const auto index=ctx.ticket & index_mask;
            if (!index || !epoch || !g.parent || !g.visual || !g.vb || !g.ib || !g.decl || !g.count ||
                !g.triangles || !g.stride || !w || !wvp || !g.mode || g.mode>5 || ctx.mode!=g.mode) return false;
            if (ctx.mode>1 ? (!rows || !g.bones || g.bones>256) : (g.bones!=0)) return false;
            const unsigned bytes=g.bones*48;
            if (index>max_slots) return false;
            auto& a=slots[index-1];
            if (a.epoch==epoch)
            {
                if ((a.binding.ticket ^ ctx.ticket)!=second_bit) return false;
                const bool equal=a.binding.key()==ctx.key() && a.mesh.key()==g.key() &&
                    !std::memcmp(a.world,w,64) && !std::memcmp(a.wvp,wvp,64) &&
                    (!bytes || !std::memcmp(pool+a.offset,rows,bytes));
                a.epoch=0; // A pair can remove at most one draw.
                return equal;
            }
            if (bytes>pool_bytes-used) return false;
            a.binding=ctx;
            a.mesh=g;
            a.offset=used;
            std::memcpy(a.world,w,64);
            std::memcpy(a.wvp,wvp,64);
            if (bytes) std::memcpy(pool+used,rows,bytes);
            used+=bytes;
            pending=&a;
            return false;
        }
        void commit(saved* pending) { if (pending) pending->epoch=epoch; }
    };
    inline cache draws;
}
