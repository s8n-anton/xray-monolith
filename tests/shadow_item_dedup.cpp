#include "../src/Layers/xrRenderPC_R4/ShadowItemDedup.h"
#include <cassert>
#include <cstdio>

int main()
{
    using namespace gra_item;
    assert(enabled && !packet && !active && target==4);
    {
        target_scope sun(0);
        { target_scope light(3); assert(target == 3); }
        assert(target == 0);
    }
    assert(target == 4);
    int dm, world, queue, other;
    unsigned first, next;
    {
        submission root(&dm,&world,false);
        assert(active==&root);
        first=root.ticket(&dm,&world,&queue,0);
        assert(first==1 && root.ticket(&dm,&world,&queue,1)==2);
        {
            submission nested(&dm,&other,true);
            assert(active==&nested);
            assert(!nested.ticket(&dm,&world,&queue,2));
            assert(nested.ticket(&dm,&other,&queue,2)==(food_bit|3));
        }
        assert(active==&root);
        root.second=true;
        assert(!root.ticket(&other,&world,&queue,3));
        assert(!root.ticket(&dm,&world,&other,3));
        next=root.ticket(&dm,&world,&queue,3);
        assert((next^first)==second_bit);
        assert(root.ticket(&dm,&world,&queue,4)==(second_bit|2));
        assert(!root.ticket(&dm,&world,&queue,5));
    }
    assert(!active);
    assert(shader_mode("shadow_direct_model")==1 && shader_mode("shadow_direct_model_4")==5);
    assert(!shader_mode(nullptr) && !shader_mode("shadow_direct_model_aref_1"));
    assert(!shader_mode("shadow_direct_model_") && !shader_mode("shadow_direct_model_21"));
    float w[16]{},vp[16]{},pose[24]{};
    context ctx{first,1,2,3,4,5,6,7,8,1,3};
    geometry geo{1,2,3,4,5,3,44,123,2,41,2};
    auto submit=[&](context binding, geometry mesh, bool commit=true){
        saved* p=nullptr;
        bool skip=draws.check(binding,mesh,w,vp,pose,p);
        if(commit) draws.commit(p);
        return skip;
    };
    auto second=ctx;
    second.ticket=next;
    auto begin=[&](){draws.begin();assert(!submit(ctx,geo));};
    begin();assert(submit(second,geo));

    draws.begin();assert(!submit(second,geo));assert(submit(ctx,geo));
    draws.begin();assert(!submit(ctx,geo,false));assert(!submit(second,geo));
    begin();draws.begin();assert(!submit(second,geo));
    begin();assert(!submit(ctx,geo));
    begin();++pose[23];assert(!submit(second,geo));
    begin();++w[15];assert(!submit(second,geo));
    begin();++vp[12];assert(!submit(second,geo));
    for(auto member:{&context::pass,&context::vs,&context::ps,&context::state,&context::textures,
        &context::constants,&context::object,&context::world})
    {
        begin();auto b=second; ++(b.*member);assert(!submit(b,geo));
    }
    for(auto member:{&geometry::parent,&geometry::visual,&geometry::vb,&geometry::ib,&geometry::decl})
    {
        begin();auto m=geo; ++(m.*member);assert(!submit(second,m));
    }
    for(auto member:{&geometry::mode,&geometry::stride,&geometry::first,&geometry::count,&geometry::triangles})
    {
        begin();auto m=geo; ++(m.*member);assert(!submit(second,m));
    }
    begin();auto b=second;++b.cull;assert(!submit(b,geo));
    begin();b=second;b.ticket|=food_bit;assert(!submit(b,geo));
    draws.begin();draws.used=pool_bytes;assert(!submit(ctx,geo));
    b.ticket=max_slots+1;assert(!submit(b,geo));
    ctx.mode=second.mode=geo.mode=1; geo.bones=0;
    ctx.ticket|=food_bit;second.ticket|=food_bit;
    begin();assert(submit(second,geo));
    draws.epoch=~0u;draws.begin();assert(draws.epoch==1 && !submit(second,geo));
    puts("PASS item origins, sort order, committed draw, projection, pose, binding, range, limits");
}
