#ifndef DS_H
#define DS_H

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

#ifndef ARENA_ASSERT

#ifdef NDEBUG
#define ARENA_ASSERT(x)                                                                               \
    do {                                                                                              \
        if (!(x)) {                                                                                   \
            fprintf(stderr, "[ERROR] %s:%d: Arena assert failed: " #x "\n", __FILE_NAME__, __LINE__); \
            exit(1);                                                                                  \
        }                                                                                             \
    } while (0)
#else
#define ARENA_ASSERT(x) assert(x)
#endif

#endif

typedef struct Arena {
    void *data;
    size_t alignment;
    size_t used;
    size_t capacity;
} Arena;

Arena arena_create(size_t capacity, size_t alignment);
void arena_destroy(Arena *arena);
void arena_clear(Arena *arena);
void *arena_alloc(Arena *arena, size_t size);
void *arena_alloc_unaligned(Arena *arena, size_t size);
void *arena_realloc(Arena *arena, void *old_ptr, size_t old_size, size_t new_size);

#define DA_APPEND(arena, da, value)                                                                \
    do {                                                                                           \
        if ((da)->count >= (da)->capacity) {                                                       \
            const size_t new_capacity = (da)->capacity == 0 ? 1 : (da)->capacity * 2;              \
            (da)->items = arena_realloc(arena, (da)->items, (da)->capacity * sizeof(*(da)->items), \
                                        new_capacity * sizeof(*(da)->items));                      \
            (da)->capacity = new_capacity;                                                         \
        }                                                                                          \
        (da)->items[(da)->count++] = (value);                                                      \
    } while (0)

typedef struct StringView {
    size_t length;
    char *chars;
} StringView;

typedef struct String {
    size_t length;
    char *chars;
} String;

typedef struct {
    String name;
    String value;
} StringKeyValue;

typedef struct {
    StringKeyValue *items;
    size_t count;
    size_t capacity;
} StringMap;

typedef struct StringBuilder {
    Arena *arena;
    size_t length;
    size_t capacity;
    char *chars;
} StringBuilder;

#define SV_FMT "%.*s"
#define SV_ARG(sv) (int)(sv).length, (sv).chars

StringView sv_on_cstr(const char *cstr);
String nts_on_cstr(const char *cstr);
StringView sv_slice(StringView sv, size_t start, size_t end);
StringView sv_copy_to_arena(Arena *arena, StringView sv);
String cstr_copy_to_arena(Arena *arena, const char *cstr);
String nts_create_formatted(Arena *arena, const char *format, ...) __attribute__((format(printf, 2, 3)));
void sv_chop_left(StringView *sv, size_t n);
void nts_chop_left(String *s, size_t n);
bool sv_equals(StringView sv1, StringView sv2);
bool nts_equals(String s1, String s2);
// Transfer ownership of the remaining memory in arena to the StringBuilder
// Nothing else can alloc on the arena until the SB is released as the arena spare capacity is shrunk to zero
StringBuilder sb_create_and_borrow_arena(Arena *arena);
// Updates the arena with the memory the StringBuilder used to transfer ownership bac
StringView sb_complete_and_release_arena(StringBuilder *sb);
String sb_complete_as_nts_and_release_arena(StringBuilder *sb);
StringBuilder *sb_append_char(StringBuilder *sb, char c);
StringBuilder *sb_append_sv(StringBuilder *sb, StringView sv);
StringBuilder *sb_append_cstr(StringBuilder *sb, const char *cstr);
StringBuilder *sb_append_formatted(StringBuilder *sb, const char *format, ...) __attribute__((format(printf, 2, 3)));
StringBuilder *sb_append_strftime(StringBuilder *sb, const char *format, const struct tm *tm);
StringView sv_on_nts(String string);

#define MAP_PUT_NTS(arena, map, key, val)      \
    do {                                       \
        __auto_type _map = (map);              \
        __auto_type _arena = (arena);          \
        __auto_type _val = (val);              \
        __typeof__(_map->items[0]) _member = { \
            .name = (key),                     \
            .value = (_val),                   \
        };                                     \
        DA_APPEND(_arena, _map, _member);      \
    } while (0)

#define MAP_PUT(arena, map, key, val)          \
    do {                                       \
        __auto_type _map = (map);              \
        __auto_type _arena = (arena);          \
        __auto_type _val = (val);              \
        __typeof__(_map->items[0]) _member = { \
            .name = (nts_on_cstr(key)),        \
            .value = (_val),                   \
        };                                     \
        DA_APPEND(_arena, _map, _member);      \
    } while (0)

#define MAP_GET(map, key)                                                           \
    ({                                                                              \
        __typeof__(&(map)->items[0].value) _val = NULL;                             \
        if ((map) != NULL) {                                                        \
            for (size_t _i = 0; _i < (map)->count; ++_i) {                          \
                if (sv_equals(sv_on_cstr(key), sv_on_nts((map)->items[_i].name))) { \
                    _val = &(map)->items[_i].value;                                 \
                    break;                                                          \
                }                                                                   \
            }                                                                       \
        }                                                                           \
        _val;                                                                       \
    })

#define OPTIONAL(val) {true, val}

#ifdef DS_IMPLEMENTATION

static size_t align_up(const size_t x, const size_t alignment) { return x + (alignment - 1) & ~(alignment - 1); }

Arena arena_create(const size_t capacity, const size_t alignment) {
    ARENA_ASSERT(__builtin_popcountll(alignment) == 1);
    void *data = aligned_alloc(alignment, align_up(capacity, alignment));

    ARENA_ASSERT(data);

    return (Arena){data, alignment, 0, capacity};
}

void arena_destroy(Arena *arena) {
    free(arena->data);
    *arena = (Arena){0};
}

void arena_clear(Arena *arena) { arena->used = 0; }

void *arena_alloc(Arena *arena, const size_t size) {
    const size_t offset = align_up(arena->used, arena->alignment);

    ARENA_ASSERT(offset <= arena->capacity && size <= arena->capacity - offset);

    arena->used = offset + size;
    return arena->data + offset;
}

void *arena_alloc_unaligned(Arena *arena, const size_t size) {
    ARENA_ASSERT(arena->used <= arena->capacity && size <= arena->capacity - arena->used);

    void *new = arena->data + arena->used;
    arena->used += size;
    return new;
}

void *arena_realloc(Arena *arena, void *old_ptr, const size_t old_size, const size_t new_size) {
    if (new_size <= old_size) return old_ptr;

    // Arena has not grown so we can expand the existing allocation
    if (arena->data + arena->used == old_ptr + old_size) {
        ARENA_ASSERT(new_size - old_size <= arena->capacity - arena->used);
        arena->used += new_size - old_size;
        return old_ptr;
    }

    const size_t offset = align_up(arena->used, arena->alignment);

    ARENA_ASSERT(offset <= arena->capacity && new_size <= arena->capacity - offset);

    arena->used = offset + new_size;

    void *new_ptr = arena->data + offset;
    memcpy(new_ptr, old_ptr, old_size);
    return new_ptr;
}

StringView sv_on_cstr(const char *cstr) { return (StringView){strlen(cstr), (char *)cstr}; }

String nts_on_cstr(const char *cstr) { return (String){strlen(cstr), (char *)cstr}; }

StringView sv_slice(const StringView sv, size_t start, size_t end) {
    if (start > sv.length) start = sv.length;
    if (end > sv.length) end = sv.length;
    if (end < start) end = start;
    return (StringView){end - start, sv.chars + start};
}

StringView sv_copy_to_arena(Arena *arena, const StringView sv) {
    StringView dest = {0};
    dest.chars = arena_alloc_unaligned(arena, sv.length);
    memcpy(dest.chars, sv.chars, sv.length);
    dest.length = sv.length;
    return dest;
}

String cstr_copy_to_arena(Arena *arena, const char *cstr) {
    const StringView on_cstr = sv_on_cstr(cstr);

    StringView sv = {0};
    sv.chars = arena_alloc_unaligned(arena, on_cstr.length + 1);
    memcpy(sv.chars, on_cstr.chars, on_cstr.length);
    sv.chars[on_cstr.length] = 0;
    sv.length = on_cstr.length;

    return (String){sv.length, sv.chars};
}

String nts_create_formatted(Arena *arena, const char *format, ...) {
    String dest = {0};

    va_list args, args_copy;
    va_start(args, format);

    va_copy(args_copy, args);
    const int len = vsnprintf(NULL, 0, format, args_copy);
    va_end(args_copy);

    dest.chars = arena_alloc_unaligned(arena, len + 1);
    vsnprintf(dest.chars, len + 1, format, args);

    va_end(args);

    dest.length = len;
    return dest;
}

void sv_chop_left(StringView *sv, const size_t n) {
    const size_t chop_amount = n > sv->length ? sv->length : n;
    sv->chars += chop_amount;
    sv->length -= chop_amount;
}

void nts_chop_left(String *s, const size_t n) {
    const size_t chop_amount = n > s->length ? s->length : n;
    s->chars += chop_amount;
    s->length -= chop_amount;
}

bool sv_equals(const StringView sv1, const StringView sv2) {
    if (sv1.length != sv2.length) return false;

    for (size_t i = 0; i < sv1.length; ++i) {
        if (sv1.chars[i] != sv2.chars[i]) return false;
    }

    return true;
}

bool nts_equals(const String s1, const String s2) {
    if (s1.length != s2.length) return false;

    for (size_t i = 0; i < s1.length; ++i) {
        if (s1.chars[i] != s2.chars[i]) return false;
    }

    return true;
}

StringBuilder sb_create_and_borrow_arena(Arena *arena) {
    const StringBuilder sb = {
        .arena = arena,
        .length = 0,
        .capacity = arena->capacity - arena->used,
        .chars = arena->data + arena->used,
    };
    arena->capacity = arena->used;
    return sb;
}

StringView sb_complete_and_release_arena(StringBuilder *sb) {
    // The sb_ functions should check bounds and never allow this
    assert(sb->length <= sb->capacity);

    const StringView sv = {sb->length, sb->chars};

    sb->arena->capacity += sb->capacity;
    sb->arena->used += sb->length;
    sb->capacity = 0;
    sb->length = 0;
    return sv;
}

String sb_complete_as_nts_and_release_arena(StringBuilder *sb) {
    sb_append_char(sb, 0);

    // The sb_ functions should check bounds and never allow this
    assert(sb->length <= sb->capacity);

    // Null-terminator not included in length
    const String str = {sb->length - 1, sb->chars};

    sb->arena->capacity += sb->capacity;
    sb->arena->used += sb->length;
    sb->capacity = 0;
    sb->length = 0;
    return str;
}

StringBuilder *sb_append_char(StringBuilder *sb, const char c) {
    ARENA_ASSERT(sb->length < sb->capacity);
    sb->chars[sb->length++] = c;
    return sb;
}

StringBuilder *sb_append_sv(StringBuilder *sb, const StringView sv) {
    ARENA_ASSERT(sb->length + sv.length <= sb->capacity);
    memcpy(sb->chars + sb->length, sv.chars, sv.length);
    sb->length += sv.length;
    return sb;
}

StringBuilder *sb_append_cstr(StringBuilder *sb, const char *cstr) {
    const size_t len = strlen(cstr);
    ARENA_ASSERT(sb->length + len <= sb->capacity);
    memcpy(sb->chars + sb->length, cstr, len);
    sb->length += len;
    return sb;
}

StringBuilder *sb_append_formatted(StringBuilder *sb, const char *format, ...) {
    va_list args, args_copy;
    va_start(args, format);

    va_copy(args_copy, args);
    const int len = vsnprintf(NULL, 0, format, args_copy);
    va_end(args_copy);

    // We need space for the null-terminator produced by printf
    ARENA_ASSERT(sb->length + len + 1 <= sb->capacity);

    vsnprintf(sb->chars + sb->length, len + 1, format, args);
    va_end(args);

    // Don't include the null-terminator in the resulting string
    sb->length += len;
    return sb;
}

StringBuilder *sb_append_strftime(StringBuilder *sb, const char *format, const struct tm *tm) {
    const size_t available = sb->capacity - sb->length;

    const size_t len = strftime(sb->chars + sb->length, available, format, tm);

    ARENA_ASSERT(len > 0);

    sb->length += len;
    return sb;
}

StringView sv_on_nts(const String string) { return (StringView){string.length, string.chars}; }

#endif  // DS_IMPLEMENTATION
#endif  // DS_H