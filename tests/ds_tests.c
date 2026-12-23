#define DS_IMPLEMENTATION
#include "../ds.h"

int main(int argc, char *argv[]) {
    Arena arena = arena_create(1024 * 1024, 8);
    Arena string_arena = arena_create(1024 * 1024, 1);

    String nts = nts_create_formatted(&string_arena, "%d", 67);
    nts_create_formatted(&string_arena, "%d", 69);

    arena_destroy(&arena);
}