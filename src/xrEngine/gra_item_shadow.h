#pragma once
#include <cstddef>

// Relate only the two base calls of one item. Nested submissions restore the caller.
// The first pass's unsorted queue position is unique within this projection.
namespace gra_item
{
    constexpr unsigned second_bit=0x80000000u, food_bit=0x40000000u, index_mask=food_bit-1;
    struct submission;
    inline thread_local submission* active=nullptr;
    struct submission
    {
        submission* previous;
        const void *manager, *world, *queue=nullptr;
        unsigned base=0, count=0, cursor=0, kind;
        bool second=false;
        submission(const void* dm, const void* transform, bool food)
            : previous(active), manager(dm), world(transform), kind(food ? food_bit : 0u)
        {
            active=this;
        }
        submission(const submission&)=delete;
        submission& operator=(const submission&)=delete;
        ~submission() { active=previous; }
        unsigned ticket(const void* dm, const void* transform, const void* q, std::size_t size)
        {
            if (manager!=dm || world!=transform || !world || !q || size>=index_mask) return 0;
            if (!second)
            {
                if (!queue) { queue=q; base=unsigned(size); }
                if (q!=queue || size!=base+count) return 0;
                return kind | (base + ++count);
            }
            if (q!=queue || cursor>=count || size<base+count) return 0;
            return kind | second_bit | (base + ++cursor);
        }
    };
}
