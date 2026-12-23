#ifndef JSON_H
#define JSON_H

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdint.h>

#include "ds.h"

enum JsonError {
    JSON_OK = 0,
    JSONE_GEN_NUM_INVALID,
    JSONE_GEN_DEPTH_LIMIT_EXCEEDED,
    JSONE_GEN_UTF8_INVALID,
    JSONE_PARSE_CHARACTER_UNEXPECTED,
    JSONE_PARSE_NUMBER_INVALID,
    JSONE_PARSE_STRING_UNCLOSED,
    JSONE_PARSE_BACKLASH_ESCAPE_INVALID,
    JSONE_PARSE_CONTROL_CHARACTER_UNESCAPED,
    JSONE_PARSE_HEX_ESCAPE_INVALID,
    JSONE_PARSE_UTF8_INVALID,
    JSONE_PARSE_TOKEN_UNEXPECTED,
    JSONE_PARSE_ARRAY_SEPARATOR_MISSING,
    JSONE_PARSE_OBJECT_SEPARATOR_MISSING,
    JSONE_PARSE_OBJECT_NAME_MISSING,
    JSONE_PARSE_NAME_SEPARATOR_MISSING,
    JSONE_PARSE_DEPTH_LIMIT_EXCEEDED,
};

enum JsonType { JSON_OBJECT, JSON_ARRAY, JSON_NUMBER, JSON_STRING, JSON_BOOLEAN, JSON_NULL };

typedef struct JsonValue JsonValue;
typedef struct JsonMember JsonMember;

typedef struct JsonObject {
    JsonMember *items;
    size_t count;
    size_t capacity;
} JsonObject;

typedef struct JsonArray {
    JsonValue *items;
    size_t count;
    size_t capacity;
} JsonArray;

struct JsonValue {
    enum JsonType type;
    union {
        JsonObject object;
        JsonArray array;
        String string;
        double number;
        bool boolean;
    };
};

struct JsonMember {
    String name;
    JsonValue value;
};

enum JsonKind {
    JSON_KIND_BEGIN_ARRAY,
    JSON_KIND_BEGIN_OBJECT,
    JSON_KIND_END_ARRAY,
    JSON_KIND_END_OBJECT,
    JSON_KIND_NAME_SEPARATOR,
    JSON_KIND_VALUE_SEPARATOR,
    JSON_KIND_STRING,
    JSON_KIND_NUMBER,
    JSON_KIND_BOOLEAN,
    JSON_KIND_NULL,
    JSON_KIND_EOF,
};

typedef struct Token {
    enum JsonKind kind;
    union {
        String string;
        double number;
        bool boolean;
    };
} Token;

#define JSON_DEPTH_LIMIT 32

#define JSON_STR(...) #__VA_ARGS__

char *json_error_get_message(enum JsonError err);

// ==================== Creating JSON structures ====================

JsonValue json_object(JsonObject object);
JsonValue json_array(JsonArray array);
JsonValue json_string(String string);
JsonValue json_number(double number);
JsonValue json_bool(bool boolean);
JsonValue json_null();
void jsonobj_add_string(Arena *arena, JsonObject *object, const char *name, const char *value);
JsonValue json_value_from_string_map(Arena *arena, StringMap string_map);

// ==================== Accessing JSON structures ====================

JsonValue *jsonobj_get(const JsonObject *object, StringView name);
JsonObject *jsonobj_get_object(const JsonObject *object, StringView name);
JsonArray *jsonobj_get_array(const JsonObject *object, StringView name);
String *jsonobj_get_string(const JsonObject *object, StringView name);
double *jsonobj_get_number(const JsonObject *object, StringView name);
bool *jsonobj_get_bool(const JsonObject *object, StringView name);
JsonValue *jsonobj_get_s(const JsonObject *object, const char *name);
JsonObject *jsonobj_get_object_s(const JsonObject *object, const char *name);
JsonArray *jsonobj_get_array_s(const JsonObject *object, const char *name);
String *jsonobj_get_string_s(const JsonObject *object, const char *name);
double *jsonobj_get_number_s(const JsonObject *object, const char *name);
bool *jsonobj_get_bool_s(const JsonObject *object, const char *name);
JsonValue *jsonarr_get(const JsonArray *array, size_t index);
JsonObject *jsonarr_get_object(const JsonArray *array, size_t index);
JsonArray *jsonarr_get_array(const JsonArray *array, size_t index);
String *jsonarr_get_string(const JsonArray *array, size_t index);
double *jsonarr_get_number(const JsonArray *array, size_t index);
bool *jsonarr_get_bool(const JsonArray *array, size_t index);

// ==================== Parsing and generating JSON ====================

enum JsonError json_parse(Arena *arena, JsonValue **result, String *error_message, StringView json_sv);
enum JsonError json_generate(Arena *arena, String *json_string, const JsonValue *value);
enum JsonError json_generate_pretty(Arena *arena, String *json_string, const JsonValue *value, int pretty_width);

#ifdef JSON_IMPLEMENTATION

char *json_error_get_message(const enum JsonError err) {
    switch (err) {
        case JSON_OK:
            return "OK";
        case JSONE_GEN_NUM_INVALID:
            return "infinity or NaN cannot be serialized";
        case JSONE_GEN_DEPTH_LIMIT_EXCEEDED:
            return "depth limit exceeded";
        case JSONE_GEN_UTF8_INVALID:
            return "invalid UTF8";
        case JSONE_PARSE_CHARACTER_UNEXPECTED:
            return "unexpected character";
        case JSONE_PARSE_NUMBER_INVALID:
            return "invalid number";
        case JSONE_PARSE_STRING_UNCLOSED:
            return "string is not closed";
        case JSONE_PARSE_BACKLASH_ESCAPE_INVALID:
            return "invalid backslash escape";
        case JSONE_PARSE_CONTROL_CHARACTER_UNESCAPED:
            return "control characters must be escaped";
        case JSONE_PARSE_HEX_ESCAPE_INVALID:
            return "invalid hex escape";
        case JSONE_PARSE_UTF8_INVALID:
            return "invalid utf8";
        case JSONE_PARSE_TOKEN_UNEXPECTED:
            return "unexpected token";
        case JSONE_PARSE_ARRAY_SEPARATOR_MISSING:
            return "array elements must be separated by a ','";
        case JSONE_PARSE_OBJECT_SEPARATOR_MISSING:
            return "object members must be separated by a ','";
        case JSONE_PARSE_OBJECT_NAME_MISSING:
            return "object members must start with a name";
        case JSONE_PARSE_NAME_SEPARATOR_MISSING:
            return "object member names must be followed by a ':'";
        case JSONE_PARSE_DEPTH_LIMIT_EXCEEDED:
            return "depth limit exceeded";
        default:
            return "Error code not recognized";
    }
}

// ==================== General macros ====================

#define JSON_TRY(expr)                              \
    do {                                            \
        enum JsonError try_err = (expr);            \
        if (try_err != JSON_OK) { return try_err; } \
    } while (0)

#define JSON_DEFER(code) \
    do {                 \
        err = code;      \
        goto defer;      \
    } while (0)

#define JSON_TRY_OR_DEFER(expr)             \
    do {                                    \
        err = (expr);                       \
        if (err != JSON_OK) { goto defer; } \
    } while (0)

// ==================== Creating JSON structures ====================

JsonValue json_object(const JsonObject object) { return (JsonValue){JSON_OBJECT, .object = object}; }
JsonValue json_array(const JsonArray array) { return (JsonValue){JSON_ARRAY, .array = array}; }
JsonValue json_string(const String string) { return (JsonValue){JSON_STRING, .string = string}; }
JsonValue json_number(const double number) { return (JsonValue){JSON_NUMBER, .number = number}; }
JsonValue json_bool(const bool boolean) { return (JsonValue){JSON_BOOLEAN, .boolean = boolean}; }
JsonValue json_null() { return (JsonValue){JSON_NULL}; }

void jsonobj_add_string(Arena *arena, JsonObject *object, const char *name, const char *value) {
    const String str = cstr_copy_to_arena(arena, value);
    MAP_PUT_NTS(arena, object, cstr_copy_to_arena(arena, name), json_string(str));
}

JsonValue json_value_from_string_map(Arena *arena, const StringMap string_map) {
    JsonObject obj = {0};
    for (int i = 0; i < string_map.count; ++i) {
        MAP_PUT_NTS(arena, &obj, string_map.items[i].name, json_string(string_map.items[i].value));
    }
    return json_object(obj);
}

// ==================== Lexing JSON ====================

static enum JsonError json_lex_number(Token *token, StringView *sv) {
    enum State {
        START,
        AFTER_MINUS,
        LEADING_ZERO,
        LEADING_DIGIT,
        INT_DIGITS,
        FRACTION_DIGITS,
        EXPONENT,
        EXPONENT_SIGN,
        EXPONENT_DIGITS,
        END
    };

    const char *s = sv->chars;
    const size_t len = sv->length;

    int i = 0;
    enum State state = START;
    while (1) {
        switch (state) {
            case START:
                if (len == i) return JSONE_PARSE_CHARACTER_UNEXPECTED;
                if (isdigit((u8)s[i])) {
                    if (s[i] != '0') {
                        state = LEADING_DIGIT;
                    } else {
                        state = LEADING_ZERO;
                    }
                } else if (s[i] == '-') {
                    state = AFTER_MINUS;
                } else {
                    return JSONE_PARSE_CHARACTER_UNEXPECTED;
                }
                break;
            case AFTER_MINUS:
                if (len == i) return JSONE_PARSE_CHARACTER_UNEXPECTED;
                if (isdigit((u8)s[i])) {
                    if (s[i] != '0') {
                        state = LEADING_DIGIT;
                    } else {
                        state = LEADING_ZERO;
                    }
                } else {
                    return JSONE_PARSE_CHARACTER_UNEXPECTED;
                }
                break;
            case LEADING_ZERO:
                if (len == i) {  // NOLINT(bugprone-branch-clone)
                    state = END;
                } else if (s[i] == '.') {
                    state = FRACTION_DIGITS;
                } else if (s[i] == 'e' || s[i] == 'E') {
                    state = EXPONENT;
                } else {
                    state = END;
                }
                break;
            case LEADING_DIGIT:
            case INT_DIGITS:
                if (len == i) {  // NOLINT(bugprone-branch-clone)
                    state = END;
                } else if (isdigit((u8)s[i])) {
                    state = INT_DIGITS;
                } else if (s[i] == '.') {
                    state = FRACTION_DIGITS;
                } else if (s[i] == 'e' || s[i] == 'E') {
                    state = EXPONENT;
                } else {
                    state = END;
                }
                break;
            case FRACTION_DIGITS:
                // If we go to the END state here right after the . like "1." it is not valid according to RFC. JS
                // accepts "1." though.
                if (len == i) {  // NOLINT(bugprone-branch-clone)
                    state = END;
                } else if (isdigit((u8)s[i])) {
                    state = FRACTION_DIGITS;
                } else if (s[i] == 'e' || s[i] == 'E') {
                    state = EXPONENT;
                } else {
                    state = END;
                }
                break;
            case EXPONENT:
                if (len == i) return JSONE_PARSE_CHARACTER_UNEXPECTED;
                if (isdigit((u8)s[i])) {
                    state = EXPONENT_DIGITS;
                } else if (s[i] == '+' || s[i] == '-') {
                    state = EXPONENT_SIGN;
                } else {
                    return JSONE_PARSE_CHARACTER_UNEXPECTED;
                }
                break;
            case EXPONENT_SIGN:
                if (len == i) return JSONE_PARSE_CHARACTER_UNEXPECTED;
                if (isdigit((u8)s[i])) {
                    state = EXPONENT_DIGITS;
                } else {
                    return JSONE_PARSE_CHARACTER_UNEXPECTED;
                }
                break;
            case EXPONENT_DIGITS:
                if (len == i || !isdigit((u8)s[i])) {
                    state = END;
                } else {
                    state = EXPONENT_DIGITS;
                }
                break;
            case END: {
                i--;
                // Copy to buffer to use strtod which expects null-termination
                if (i >= 60) return JSONE_PARSE_NUMBER_INVALID;
                char buf[64] = {0};
                memcpy(buf, sv->chars, i);

                char *end;
                *token = (Token){JSON_KIND_NUMBER, .number = strtod(buf, &end)};

                // If the state machine is correct strtod should parse the same length
                assert(end - buf == i);

                sv_chop_left(sv, i);
                return JSON_OK;
            }
        }
        i++;
    }
}

// We allow / when parsing but no need to generate it
static const char PARSE_BACKSLASH_ESCAPE_MAP[256] = {
    ['"'] = '"', ['\\'] = '\\', ['b'] = '\b', ['f'] = '\f', ['n'] = '\n', ['r'] = '\r', ['t'] = '\t', ['/'] = '/'};
static const char GENERATE_BACKSLASH_ESCAPE_MAP[256] = {
    ['"'] = '"', ['\\'] = '\\', ['\b'] = 'b', ['\f'] = 'f', ['\n'] = 'n', ['\r'] = 'r', ['\t'] = 't'};

// region UTF8 decode state machine table
// clang-format off
static const u8 UTF8D[] = {
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 00..1f
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 20..3f
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 40..5f
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, // 60..7f
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9, // 80..9f
    7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7, // a0..bf
    8,8,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2, // c0..df
    0xa,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x3,0x4,0x3,0x3, // e0..ef
    0xb,0x6,0x6,0x6,0x5,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8,0x8, // f0..ff
    0x0,0x1,0x2,0x3,0x5,0x8,0x7,0x1,0x1,0x1,0x4,0x6,0x1,0x1,0x1,0x1, // s0..s0
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,1,1,1,1,1,0,1,0,1,1,1,1,1,1, // s1..s2
    1,2,1,1,1,1,1,2,1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,2,1,1,1,1,1,1,1,1, // s3..s4
    1,2,1,1,1,1,1,1,1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,3,1,3,1,1,1,1,1,1, // s5..s6
    1,3,1,1,1,1,1,3,1,3,1,1,1,1,1,1,1,3,1,1,1,1,1,1,1,1,1,1,1,1,1,1, // s7..s8
};
// clang-format on
// endregion

// https://bjoern.hoehrmann.de/utf-8/decoder/dfa/ without calculating the code point
static uint32_t utf8_validate(uint32_t *state, const uint32_t byte) {
    const uint32_t type = UTF8D[byte];

    *state = UTF8D[256 + *state * 16 + type];
    return *state;
}

static enum JsonError convert_four_hex_digits(uint16_t *dest, const StringView sv) {
    if (sv.length < 4) return JSONE_PARSE_HEX_ESCAPE_INVALID;

    uint16_t sum = 0;
    for (int i = 0; i < 4; ++i) {
        sum *= 16;

        const char c = sv.chars[i];
        if ('0' <= c && c <= '9') {
            sum += c - '0';
        } else if ('A' <= c && c <= 'F') {
            sum += c - 'A' + 10;
        } else if ('a' <= c && c <= 'f') {
            sum += c - 'a' + 10;
        } else {
            return JSONE_PARSE_HEX_ESCAPE_INVALID;
        }
    }
    *dest = sum;
    return JSON_OK;
}

static enum JsonError json_lex_string(Arena *string_arena, Token *token, StringView *sv) {
    if (sv->length == 0 || *sv->chars != '"') return JSONE_PARSE_CHARACTER_UNEXPECTED;
    sv_chop_left(sv, 1);

    enum JsonError err;
    StringBuilder sb = sb_create_and_borrow_arena(string_arena);

    while (sv->length > 0) {
        if (*sv->chars == '"') {
            sv_chop_left(sv, 1);

            const String lexed_sting = sb_complete_as_nts_and_release_arena(&sb);

            *token = (Token){JSON_KIND_STRING, .string = lexed_sting};
            return JSON_OK;
        }

        if (*sv->chars == '\\') {
            // Backslash escape cannot be cut off by EOF
            if (sv->length < 2) JSON_DEFER(JSONE_PARSE_BACKLASH_ESCAPE_INVALID);

            if (sv->chars[1] == 'u') {
                if (sv->length < 6) JSON_DEFER(JSONE_PARSE_HEX_ESCAPE_INVALID);

                uint16_t n;
                JSON_TRY_OR_DEFER(convert_four_hex_digits(&n, sv_slice(*sv, 2, 6)));

                // https://www.rfc-editor.org/info/rfc8259/#section-8.2 notes that the spec allows 'bit sequences that
                // cannot encode Unicode characters; for example, "\uDEAD" (a single unpaired UTF-16 surrogate)'
                // I've decided to reject invalid characters instead so they don't cause problems elsewhere.

                // UTF-16 low surrogate without a preceding high surrogate
                if (0xDC00 <= n && n <= 0xDFFF) JSON_DEFER(JSONE_PARSE_HEX_ESCAPE_INVALID);

                uint32_t code_point;
                int consumed_characters = 6;
                if (0xD800 <= n && n <= 0xDBFF) {  // UTF-16 high surrogate, MUST be followed by low surrogate
                    consumed_characters += 6;
                    if (sv->length < 12 || sv->chars[6] != '\\' || sv->chars[7] != 'u')
                        JSON_DEFER(JSONE_PARSE_HEX_ESCAPE_INVALID);

                    uint16_t low_surrogate;
                    JSON_TRY_OR_DEFER(convert_four_hex_digits(&low_surrogate, sv_slice(*sv, 8, 12)));

                    if (low_surrogate < 0xDC00 || 0xDFFF < low_surrogate) JSON_DEFER(JSONE_PARSE_HEX_ESCAPE_INVALID);

                    code_point = 0x10000 + (((n - 0xD800) << 10) | (low_surrogate - 0xDC00));
                } else {  // Not a surrogate so must be a single code point
                    code_point = n;
                }

                if (code_point <= 0x007f) {
                    sb_append_char(&sb, code_point);
                } else if (code_point <= 0x07FF) {
                    sb_append_char(&sb, 0b11000000 | ((code_point >> 6) & 0b00011111));
                    sb_append_char(&sb, 0b10000000 | (code_point & 0b00111111));
                } else if (code_point <= 0xFFFF) {
                    sb_append_char(&sb, 0b11100000 | ((code_point >> 12) & 0b00001111));
                    sb_append_char(&sb, 0b10000000 | ((code_point >> 6) & 0b00111111));
                    sb_append_char(&sb, 0b10000000 | (code_point & 0b00111111));
                } else if (code_point <= 0x10FFFF) {
                    sb_append_char(&sb, 0b11110000 | ((code_point >> 18) & 0b00000111));
                    sb_append_char(&sb, 0b10000000 | ((code_point >> 12) & 0b00111111));
                    sb_append_char(&sb, 0b10000000 | ((code_point >> 6) & 0b00111111));
                    sb_append_char(&sb, 0b10000000 | (code_point & 0b00111111));
                } else {
                    assert(0);
                }

                sv_chop_left(sv, consumed_characters);
            } else {
                // Valid escapes are "\bfnrt/
                const unsigned char c = PARSE_BACKSLASH_ESCAPE_MAP[(u8)sv->chars[1]];
                if (c == 0) JSON_DEFER(JSONE_PARSE_BACKLASH_ESCAPE_INVALID);

                sb_append_char(&sb, c);
                sv_chop_left(sv, 2);
            }
        } else if ((u8)*sv->chars < 128) {
            // Control characters must be escaped and cannot be directly in strings
            if (*sv->chars < 32) JSON_DEFER(JSONE_PARSE_CONTROL_CHARACTER_UNESCAPED);

            sb_append_char(&sb, *sv->chars);
            sv_chop_left(sv, 1);
        } else {
            const u8 *s = (u8 *)sv->chars;
            int length = 0;
            uint32_t state = 0;
            while (length++ < sv->length) {
                if (!utf8_validate(&state, *s++)) break;
            }

            if (state == 0) {  // OK
                sb_append_sv(&sb, (StringView){length, sv->chars});
                sv_chop_left(sv, length);
            } else {
                JSON_DEFER(JSONE_PARSE_UTF8_INVALID);
            }
        }
    }
    err = JSONE_PARSE_STRING_UNCLOSED;
defer:
    sb_complete_and_release_arena(&sb);
    return err;
}

static enum JsonError json_lex_token(Arena *string_arena, Token *token, StringView *sv) {
    while (sv->length > 0) {
        const u8 c = *sv->chars;
        switch (c) {
            case '[':
                *token = (Token){JSON_KIND_BEGIN_ARRAY};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case '{':
                *token = (Token){JSON_KIND_BEGIN_OBJECT};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case ']':
                *token = (Token){JSON_KIND_END_ARRAY};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case '}':
                *token = (Token){JSON_KIND_END_OBJECT};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case ':':
                *token = (Token){JSON_KIND_NAME_SEPARATOR};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case ',':
                *token = (Token){JSON_KIND_VALUE_SEPARATOR};
                sv_chop_left(sv, 1);
                return JSON_OK;
            case '"':
                return json_lex_string(string_arena, token, sv);
            case 't':
                if (sv->length >= 4 && memcmp(sv->chars, "true", 4) == 0) {
                    *token = (Token){JSON_KIND_BOOLEAN, .boolean = true};
                    sv_chop_left(sv, 4);
                    return JSON_OK;
                }
                return JSONE_PARSE_CHARACTER_UNEXPECTED;
            case 'f':
                if (sv->length >= 5 && memcmp(sv->chars, "false", 5) == 0) {
                    *token = (Token){JSON_KIND_BOOLEAN, .boolean = false};
                    sv_chop_left(sv, 5);
                    return JSON_OK;
                }
                return JSONE_PARSE_CHARACTER_UNEXPECTED;
            case 'n':
                if (sv->length >= 4 && memcmp(sv->chars, "null", 4) == 0) {
                    *token = (Token){JSON_KIND_NULL};
                    sv_chop_left(sv, 4);
                    return JSON_OK;
                }
                return JSONE_PARSE_CHARACTER_UNEXPECTED;
            default:
                if (isspace(c)) {
                    sv_chop_left(sv, 1);
                } else if (isdigit(c) || c == '-') {
                    return json_lex_number(token, sv);
                } else {
                    return JSONE_PARSE_CHARACTER_UNEXPECTED;
                }
        }
    }

    *token = (Token){JSON_KIND_EOF};
    return JSON_OK;
}

// ==================== Parsing JSON ====================

typedef struct JsonParserState {
    Arena *arena;
    StringView *json_sv;
    const size_t json_length;
} JsonParserState;

static enum JsonError json_parse_value(const JsonParserState parser, JsonValue *result, const Token *value_token,
                                       const int depth) {
    if (depth > JSON_DEPTH_LIMIT) return JSONE_PARSE_DEPTH_LIMIT_EXCEEDED;
    switch (value_token->kind) {
        case JSON_KIND_BEGIN_ARRAY: {
            JsonArray array = {0};
            bool first = true;
            while (1) {
                Token element_token;
                JSON_TRY(json_lex_token(parser.arena, &element_token, parser.json_sv));

                if (element_token.kind == JSON_KIND_END_ARRAY) {
                    // Empty array
                    if (first) break;
                    return JSONE_PARSE_TOKEN_UNEXPECTED;
                }
                first = false;

                JsonValue element_value;
                JSON_TRY(json_parse_value(parser, &element_value, &element_token, depth + 1));
                DA_APPEND(parser.arena, &array, element_value);

                Token seperator_token;
                JSON_TRY(json_lex_token(parser.arena, &seperator_token, parser.json_sv));

                if (seperator_token.kind == JSON_KIND_END_ARRAY) break;
                if (seperator_token.kind != JSON_KIND_VALUE_SEPARATOR) { return JSONE_PARSE_ARRAY_SEPARATOR_MISSING; }
            }
            *result = json_array(array);
            break;
        }
        case JSON_KIND_BEGIN_OBJECT: {
            JsonObject object = {0};
            bool first = true;
            while (1) {
                Token name_token;
                JSON_TRY(json_lex_token(parser.arena, &name_token, parser.json_sv));

                if (name_token.kind == JSON_KIND_END_OBJECT) {
                    // Empty object
                    if (first) break;
                    return JSONE_PARSE_TOKEN_UNEXPECTED;
                }
                first = false;

                if (name_token.kind != JSON_KIND_STRING) { return JSONE_PARSE_OBJECT_NAME_MISSING; }

                Token name_seperator_token;
                JSON_TRY(json_lex_token(parser.arena, &name_seperator_token, parser.json_sv));
                if (name_seperator_token.kind != JSON_KIND_NAME_SEPARATOR) {
                    return JSONE_PARSE_NAME_SEPARATOR_MISSING;
                }

                Token member_token;
                JSON_TRY(json_lex_token(parser.arena, &member_token, parser.json_sv));

                JsonValue member_value;
                JSON_TRY(json_parse_value(parser, &member_value, &member_token, depth + 1));

                const JsonMember member = {name_token.string, member_value};
                DA_APPEND(parser.arena, &object, member);

                Token value_seperator_token;
                JSON_TRY(json_lex_token(parser.arena, &value_seperator_token, parser.json_sv));

                if (value_seperator_token.kind == JSON_KIND_END_OBJECT) break;
                if (value_seperator_token.kind != JSON_KIND_VALUE_SEPARATOR) {
                    return JSONE_PARSE_OBJECT_SEPARATOR_MISSING;
                }
            }
            *result = json_object(object);
            break;
        }
        case JSON_KIND_STRING:
            *result = json_string(value_token->string);
            break;
        case JSON_KIND_NUMBER:
            *result = json_number(value_token->number);
            break;
        case JSON_KIND_BOOLEAN:
            *result = json_bool(value_token->boolean);
            break;
        case JSON_KIND_NULL:
            *result = json_null();
            break;
        default:
            return JSONE_PARSE_TOKEN_UNEXPECTED;
    }
    return JSON_OK;
}

static enum JsonError json_parser_handle_error(const JsonParserState parser, String *error_message,
                                               const enum JsonError err) {
    if (error_message) {
        *error_message = nts_create_formatted(parser.arena, "Error parsing JSON at byte %zu: %s",
                                              parser.json_length - parser.json_sv->length, json_error_get_message(err));
    }
    return err;
}

enum JsonError json_parse(Arena *arena, JsonValue **result, String *error_message, StringView json_sv) {
    const JsonParserState parser = {arena, &json_sv, json_sv.length};

    Token token;
    {
        const enum JsonError err = json_lex_token(parser.arena, &token, parser.json_sv);
        if (err != JSON_OK) return json_parser_handle_error(parser, error_message, err);
    }

    JsonValue *v = arena_alloc(arena, sizeof(JsonValue));
    {
        const enum JsonError err = json_parse_value(parser, v, &token, 0);
        if (err != JSON_OK) return json_parser_handle_error(parser, error_message, err);
    }

    Token trailing_token;
    const enum JsonError err = json_lex_token(parser.arena, &trailing_token, parser.json_sv);
    if (err != JSON_OK) return json_parser_handle_error(parser, error_message, err);
    if (trailing_token.kind != JSON_KIND_EOF) {
        return json_parser_handle_error(parser, error_message, JSONE_PARSE_TOKEN_UNEXPECTED);
    }

    *result = v;
    return JSON_OK;
}

// ==================== Reading JSON structures ====================

JsonValue *jsonobj_get(const JsonObject *object, const StringView name) {
    if (object == NULL) return NULL;
    for (size_t i = 0; i < object->count; ++i) {
        if (sv_equals(name, sv_on_nts(object->items[i].name))) return &object->items[i].value;
    }
    return NULL;
}

JsonObject *jsonobj_get_object(const JsonObject *object, const StringView name) {
    JsonValue *val = jsonobj_get(object, name);
    if (!val) return NULL;
    if (val->type == JSON_OBJECT) return &val->object;
    return NULL;
}
JsonArray *jsonobj_get_array(const JsonObject *object, const StringView name) {
    JsonValue *val = jsonobj_get(object, name);
    if (!val) return NULL;
    if (val->type == JSON_ARRAY) return &val->array;
    return NULL;
}
String *jsonobj_get_string(const JsonObject *object, const StringView name) {
    JsonValue *val = jsonobj_get(object, name);
    if (!val) return NULL;
    if (val->type == JSON_STRING) return &val->string;
    return NULL;
}
double *jsonobj_get_number(const JsonObject *object, const StringView name) {
    JsonValue *val = jsonobj_get(object, name);
    if (!val) return NULL;
    if (val->type == JSON_NUMBER) return &val->number;
    return NULL;
}
bool *jsonobj_get_bool(const JsonObject *object, const StringView name) {
    JsonValue *val = jsonobj_get(object, name);
    if (!val) return NULL;
    if (val->type == JSON_BOOLEAN) return &val->boolean;
    return NULL;
}

JsonValue *jsonobj_get_s(const JsonObject *object, const char *name) { return jsonobj_get(object, sv_on_cstr(name)); }

JsonObject *jsonobj_get_object_s(const JsonObject *object, const char *name) {
    return jsonobj_get_object(object, sv_on_cstr(name));
}
JsonArray *jsonobj_get_array_s(const JsonObject *object, const char *name) {
    return jsonobj_get_array(object, sv_on_cstr(name));
}
String *jsonobj_get_string_s(const JsonObject *object, const char *name) {
    return jsonobj_get_string(object, sv_on_cstr(name));
}
double *jsonobj_get_number_s(const JsonObject *object, const char *name) {
    return jsonobj_get_number(object, sv_on_cstr(name));
}
bool *jsonobj_get_bool_s(const JsonObject *object, const char *name) {
    return jsonobj_get_bool(object, sv_on_cstr(name));
}

JsonValue *jsonarr_get(const JsonArray *array, const size_t index) {
    if (array == NULL || index >= array->count) return NULL;
    return array->items + index;
}

JsonObject *jsonarr_get_object(const JsonArray *array, const size_t index) {
    JsonValue *val = jsonarr_get(array, index);
    if (!val) return NULL;
    if (val->type == JSON_OBJECT) return &val->object;
    return NULL;
}
JsonArray *jsonarr_get_array(const JsonArray *array, const size_t index) {
    JsonValue *val = jsonarr_get(array, index);
    if (!val) return NULL;
    if (val->type == JSON_ARRAY) return &val->array;
    return NULL;
}
String *jsonarr_get_string(const JsonArray *array, const size_t index) {
    JsonValue *val = jsonarr_get(array, index);
    if (!val) return NULL;
    if (val->type == JSON_STRING) return &val->string;
    return NULL;
}
double *jsonarr_get_number(const JsonArray *array, const size_t index) {
    JsonValue *val = jsonarr_get(array, index);
    if (!val) return NULL;
    if (val->type == JSON_NUMBER) return &val->number;
    return NULL;
}
bool *jsonarr_get_bool(const JsonArray *array, const size_t index) {
    JsonValue *val = jsonarr_get(array, index);
    if (!val) return NULL;
    if (val->type == JSON_BOOLEAN) return &val->boolean;
    return NULL;
}

// ==================== Generating JSON from a structure ====================

void json_generate_indentation(StringBuilder *sb, const int indent_width, const int depth) {
    sb_append_char(sb, '\n');
    for (int i = 0; i < indent_width * depth; ++i) { sb_append_char(sb, ' '); }
}

static enum JsonError json_generate_string(StringBuilder *sb, StringView sv) {
    sb_append_char(sb, '"');
    while (sv.length > 0) {
        if ((u8)*sv.chars < 128) {
            const u8 escaped = GENERATE_BACKSLASH_ESCAPE_MAP[*sv.chars];
            if (escaped) {
                sb_append_char(sb, '\\');
                sb_append_char(sb, escaped);
            } else if (*sv.chars < 32) {
                sb_append_formatted(sb, "\\u%.4X", *sv.chars);
            } else {
                sb_append_char(sb, *sv.chars);
            }
            sv_chop_left(&sv, 1);
        } else {
            const u8 *s = (u8 *)sv.chars;
            int length = 0;
            uint32_t state = 0;
            while (length++ < sv.length) {
                if (!utf8_validate(&state, *s++)) break;
            }

            if (state == 0) {  // OK
                sb_append_sv(sb, (StringView){length, sv.chars});
                sv_chop_left(&sv, length);
            } else {
                return JSONE_GEN_UTF8_INVALID;
            }
        }
    }
    sb_append_char(sb, '"');
    return JSON_OK;
}

static enum JsonError json_generate_inner(StringBuilder *sb, const JsonValue *value, const int pretty,
                                          const int depth) {
    if (depth > JSON_DEPTH_LIMIT) return JSONE_GEN_DEPTH_LIMIT_EXCEEDED;
    switch (value->type) {
        case JSON_OBJECT:
            sb_append_char(sb, '{');
            for (size_t i = 0; i < value->object.count; ++i) {
                if (pretty > 0) json_generate_indentation(sb, pretty, depth + 1);

                const JsonMember member = value->object.items[i];

                JSON_TRY(json_generate_string(sb, sv_on_nts(member.name)));
                sb_append_char(sb, ':');

                // When pretty-formatting add a space after the colon
                if (pretty > 0) sb_append_char(sb, ' ');

                JSON_TRY(json_generate_inner(sb, &member.value, pretty, depth + 1));

                // Last in object has no comma
                if (i != value->object.count - 1) sb_append_char(sb, ',');
            }
            if (pretty > 0 && value->object.count > 0) json_generate_indentation(sb, pretty, depth);

            sb_append_char(sb, '}');
            break;
        case JSON_ARRAY:
            sb_append_char(sb, '[');
            for (size_t i = 0; i < value->array.count; ++i) {
                if (pretty > 0) json_generate_indentation(sb, pretty, depth + 1);

                JSON_TRY(json_generate_inner(sb, value->array.items + i, pretty, depth + 1));

                // Last in array has no comma
                if (i != value->array.count - 1) sb_append_char(sb, ',');
            }
            if (pretty > 0 && value->array.count > 0) json_generate_indentation(sb, pretty, depth);

            sb_append_char(sb, ']');
            break;
        case JSON_NUMBER:
            if (!isfinite(value->number)) return JSONE_GEN_NUM_INVALID;
            sb_append_formatted(sb, "%.*G", DBL_DECIMAL_DIG, value->number);
            break;
        case JSON_STRING:
            return json_generate_string(sb, sv_on_nts(value->string));
        case JSON_BOOLEAN:
            sb_append_sv(sb, sv_on_cstr(value->boolean ? "true" : "false"));
            break;
        case JSON_NULL:
            sb_append_sv(sb, sv_on_cstr("null"));
            break;
    }
    return JSON_OK;
}

enum JsonError json_generate(Arena *arena, String *json_string, const JsonValue *value) {
    StringBuilder sb = sb_create_and_borrow_arena(arena);
    const enum JsonError err = json_generate_inner(&sb, value, 0, 0);
    const String str = sb_complete_as_nts_and_release_arena(&sb);
    if (err == JSON_OK) { *json_string = str; }
    return err;
}

enum JsonError json_generate_pretty(Arena *arena, String *json_string, const JsonValue *value, const int pretty_width) {
    StringBuilder sb = sb_create_and_borrow_arena(arena);
    const enum JsonError err = json_generate_inner(&sb, value, pretty_width, 0);
    const String str = sb_complete_as_nts_and_release_arena(&sb);
    if (err == JSON_OK) { *json_string = str; }
    return err;
}

#endif  // JSON_IMPLEMENTATION
#endif  // JSON_H
