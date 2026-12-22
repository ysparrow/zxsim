/* mappers.c - mapper number -> ops table. Add new mappers here. */
#include "nes_internal.h"

const NESMapperOps *nes_mapper_find(int mapper)
{
    static const NESMapperOps *const all[] = {
        &nes_mapper000, &nes_mapper001, &nes_mapper002, &nes_mapper003, &nes_mapper004, &nes_mapper005,
        &nes_mapper007,
        &nes_mapper009, &nes_mapper010, &nes_mapper011, &nes_mapper066, &nes_mapper069, &nes_mapper071,
        &nes_mapper206,
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++)
        if (all[i]->mapper == mapper) return all[i];
    return NULL;
}
