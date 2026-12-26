#pragma once
#include <cstring>
namespace optic_loading {
inline thread_local bool inventory_optic=false;
struct optic_context {
    bool old=inventory_optic;
    optic_context(unsigned parent,const char* path) {
        inventory_optic=parent!=0xffff && path &&
            (std::strstr(path,"\\wpn_addon_world_models\\wpn_scope_") ||
             std::strstr(path,"\\wpn_upgrade\\wpn_scope_"));
    }
    ~optic_context(){inventory_optic=old;}
};
}
