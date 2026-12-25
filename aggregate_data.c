#define DS_IMPLEMENTATION
#include "ds.h"
#define JSON_IMPLEMENTATION
#include "json.h"

// Lambda config
// #define CURL_DEBUG
#define LAMBDA_RUNTIME_IMPLEMENTATION
#ifndef LAMBDA_RUN_LOCAL
#define LAMBDA_RUNTIME_MAIN
#endif
#include <lzma.h>

#define LAMBDA_GLOBAL_ARENA_CAPACITY (1 * 1024 * 1024)
#define LAMBDA_INVOCATION_ARENA_CAPACITY (32 * 1024 * 1024)
#define LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE (8 * 1024 * 1024)
#include "lambda_runtime.h"

// In testing higher than this made little to no improvement
static const int XZ_LEVEL = 4;

// (u64)lzma_easy_encoder_memusage(4, NULL) = 49,385,995 < 50,331,648
#define XZ_MEMORY_LIMIT (48 * 1024 * 1024)

// Check we have enough memory
COMPILE_TIME_ASSERT(128 * 1024 * 1024 >
                        (LAMBDA_BASELINE_MEMORY_USE + LAMBDA_GLOBAL_ARENA_CAPACITY + LAMBDA_INVOCATION_ARENA_CAPACITY +
                         LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE + XZ_MEMORY_LIMIT),
                    aggregate_data);

static Arena *arena;
static const HttpClient *client;

typedef struct {
    time_t start;
    time_t end;
    int year;
    int month;
} TimeWindow;

static int get_last_month_time_window(TimeWindow *time_window) {
    const time_t now = time(NULL);

    struct tm tm;
    CHECK(gmtime_r(&now, &tm) == NULL, return 1, "gmtime() failed");
    tm.tm_mon--;  // If 0 timegm automatically changes it to 11 and decrements the year
    tm.tm_mday = 1;
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    const time_t month_start = timegm(&tm);

    const int year = tm.tm_year + 1900;
    const int month = tm.tm_mon + 1;

    tm.tm_mon++;
    const time_t next_month_start = timegm(&tm);

    *time_window = (TimeWindow){month_start, next_month_start, year, month};
    return 0;
}

static int get_devices_by_user(StringArray *devices, const char *user_id) {
    DDBAttributes expression_attribute_values = {0};
    MAP_PUT(arena, &expression_attribute_values, ":pk", ddb_cstr(user_id));
    DDBQueryRequest request = {
        .table_name = nts_on_cstr("UserDevice"),
        .key_condition_expression = nts_on_cstr("user_id = :pk"),
        .expression_attribute_values = expression_attribute_values,
        .index_name = OPTIONAL(nts_on_cstr("by_user")),
        .projection_expression = OPTIONAL(nts_on_cstr("PK")),
    };
    DDBQueryResponse response;
    CHECK(ddb_perform_query(arena, client, request, &response) != 0, return 1, "DDB Query failed");

    for (int i = 0; i < response.items.count; ++i) {
        DDBItem item = response.items.items[i];

        String *pk = ddb_get_string(item, "PK");
        CHECK(!pk, return 1, "Device item missing PK");

        String device_id = *pk;
        nts_chop_left(&device_id, 7);

        CHECK(device_id.count < 1, return 1, "invalid device_id, PK=" SV_FMT, SV_ARG((*pk)));
        DA_APPEND(arena, devices, device_id);
    }

    return 0;
}

static int get_xz_uncompressed_size(const u8 *input, const size_t input_size, u64 *uncompressed_size) {
    if (input_size < LZMA_STREAM_HEADER_SIZE) return 1;

    lzma_stream_flags footer;
    lzma_ret ret = lzma_stream_footer_decode(&footer, input + input_size - LZMA_STREAM_HEADER_SIZE);
    CHECK(ret != LZMA_OK, return 1, "Failed to decode LZMA footer: %d", ret);

    const u64 index_size = footer.backward_size;
    CHECK(index_size > input_size - 2 * LZMA_STREAM_HEADER_SIZE, return 1,
          "Unexpected LZMA index size: %lu. Input size: %zu", index_size, index_size);

    const size_t index_offset = input_size - LZMA_STREAM_HEADER_SIZE - index_size;

    lzma_index *index = NULL;
    u64 memlimit = XZ_MEMORY_LIMIT;
    size_t in_pos = 0;
    ret = lzma_index_buffer_decode(&index, &memlimit, NULL, input + index_offset, &in_pos, index_size);
    CHECK(ret != LZMA_OK, return 1, "Failed to decode LZMA index: %d", ret);

    *uncompressed_size = lzma_index_uncompressed_size(index);
    lzma_index_end(index, NULL);
    return 0;
}

static int encode_xz(const u8 *in, const size_t in_size, u8 **out, size_t *out_size) {
    const size_t out_buffer_size = lzma_stream_buffer_bound(in_size);
    *out = arena_alloc(arena, out_buffer_size);
    *out_size = 0;
    const lzma_ret ret =
        lzma_easy_buffer_encode(XZ_LEVEL, LZMA_CHECK_CRC64, NULL, in, in_size, *out, out_size, out_buffer_size);
    CHECK(ret != LZMA_OK, return 1, "LZMA encode failed: %d", ret);
    return 0;
}

static int decode_xz(const u8 *in, const size_t in_size, u8 **out, size_t *out_size) {
    u64 index_uncompressed_size;
    CHECK(get_xz_uncompressed_size(in, in_size, &index_uncompressed_size), return 1,
          "Failed to get xz uncompressed size");

    u64 memlimit = XZ_MEMORY_LIMIT;
    size_t in_pos = 0;
    *out = arena_alloc(arena, index_uncompressed_size);
    size_t actual_uncompressed_size = 0;
    const lzma_ret ret = lzma_stream_buffer_decode(&memlimit, 0, NULL, in, &in_pos, in_size, *out,
                                                   &actual_uncompressed_size, index_uncompressed_size);
    CHECK(ret != LZMA_OK, return 1, "LZMA decode failed: %d", ret);
    CHECK(in_pos != in_size, return 1, "LZMA decode failed: input data is %zu bytes, but processed %zu bytes", in_size,
          in_pos);
    CHECK(index_uncompressed_size != actual_uncompressed_size, return 1,
          "LZMA decode failed: uncompressed size expected to be %zu bytes, but was %zu bytes", index_uncompressed_size,
          actual_uncompressed_size);

    *out_size = actual_uncompressed_size;
    return 0;
}

static int load_from_table_to_s3(String device, TimeWindow time_window) {
    DDBAttributes expression_attribute_values = {0};
    MAP_PUT(arena, &expression_attribute_values, ":d", ddb_string(device));

    // DDB BETWEEN is inclusive, so subtract 1 to get the last millisecond of the window but not include
    // the first millisecond of the next window.
    MAP_PUT(arena, &expression_attribute_values, ":start", ddb_number(time_window.start * 1000));
    MAP_PUT(arena, &expression_attribute_values, ":end", ddb_number(time_window.end * 1000 - 1));

    StringMap expression_attribute_names = {0};
    MAP_PUT(arena, &expression_attribute_names, "#t", nts_on_cstr("time"));

    const DDBQueryRequest query_request = {
        .table_name = nts_on_cstr("MeasurementsTable"),
        .key_condition_expression = nts_on_cstr("device_id = :d AND #t BETWEEN :start and :end"),
        .expression_attribute_values = expression_attribute_values,
        .expression_attribute_names = OPTIONAL(expression_attribute_names),
    };
    DDBQueryResponse query_response;
    CHECK(ddb_perform_query(arena, client, query_request, &query_response) != 0, return 1, "DDB Query failed");

    if (query_response.items.count == 0) {
        LOG_WARN("Found no data for device: " SV_FMT, SV_ARG(device));
        return 0;
    }

    struct Measurement {
        u64 timestamp_ms;
        float humidity;
        float temperature;
    };

    const size_t struct_size = sizeof(struct Measurement);
    const size_t data_size = query_response.items.count * struct_size;

    u8 *data = arena_alloc(arena, data_size);
    u8 *p = data;

    for (int i = 0; i < query_response.items.count; ++i) {
        DDBItem item = query_response.items.items[i];

        const double *humidity = ddb_get_number(item, "humidity");
        const double *temperature = ddb_get_number(item, "temperature");
        const double *timestamp = ddb_get_number(item, "time");

        CHECK(!humidity || !temperature || !timestamp, return 1, "Invalid data for device_id=" SV_FMT, SV_ARG(device));

        const struct Measurement m = {
            .timestamp_ms = (u64)*timestamp,
            .humidity = (float)*humidity,
            .temperature = (float)*temperature,
        };
        memcpy(p, &m, struct_size);
        p += struct_size;
    }

    LOG_INFO("Compressing data");
    u8 *out;
    size_t out_size;
    CHECK(encode_xz(data, data_size, &out, &out_size), return 1, "Failed to compress data");

    const String key =
        nts_create_formatted(arena, SV_FMT "/%d/%d.kk.xz", SV_ARG(device), time_window.year, time_window.month);
    const S3PutObjectRequest put_object_request = {
        .bucket = nts_on_cstr("kuuki-aggregated-data"),
        .key = key,
        .data = out,
        .data_size = out_size,
        .storage_class = OPTIONAL(nts_on_cstr("STANDARD_IA")),
    };

    LOG_INFO("Starting upload: " SV_FMT, SV_ARG(key));
    CHECK(s3_put_object(arena, client, put_object_request), return 1, "Failed to upload");
    LOG_INFO("Completed upload");

    return 0;
}

LambdaResponse failure_response() { return lambda_failed("UnexpectedError", nts_on_cstr("UnexpectedError")); }

LambdaResponse handler(Arena *global_arena, Arena *invocation_arena, const HttpClient *http_client,
                       const JsonValue *event) {
    arena = invocation_arena;
    client = http_client;

    TimeWindow time_window = {0};
    if (get_last_month_time_window(&time_window)) return failure_response();

    StringArray devices = {0};
    if (get_devices_by_user(&devices, "adam")) return failure_response();
    LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);

    for (int i = 0; i < devices.count; ++i) {
        LOG_INFO("Processing device: " SV_FMT, SV_ARG(devices.items[i]));
        const size_t arena_mark = arena->count;
        load_from_table_to_s3(devices.items[i], time_window);
        LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);
        arena->count = arena_mark;
    }

    LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);
    return lambda_ok(json_string(nts_on_cstr("OK")));
}

// TODO yearly aggregation
// TODO better way of running lambdas locally