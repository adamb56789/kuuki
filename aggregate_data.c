#define DS_IMPLEMENTATION
#include "ds.h"
#define JSON_IMPLEMENTATION
#include <lzma.h>

#include "json.h"

// Lambda config
#define LAMBDA_RUNTIME_IMPLEMENTATION
#define LAMBDA_RUNTIME_MAIN
#define LAMBDA_GLOBAL_ARENA_CAPACITY (1 * 1024 * 1024)
#define LAMBDA_INVOCATION_ARENA_CAPACITY (32 * 1024 * 1024)
#define LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE (8 * 1024 * 1024)
#include "lambda_runtime.h"

// Higher than this made little to no improvement.
static const int XZ_LEVEL = 4;

// (u64)lzma_easy_encoder_memusage(4, NULL) = 49,385,995 < 50,331,648
#define XZ_MEMORY_LIMIT (48 * 1024 * 1024)

// Check we have enough memory
COMPILE_TIME_ASSERT(128 * 1024 * 1024 >
                        (LAMBDA_BASELINE_MEMORY_USE + LAMBDA_GLOBAL_ARENA_CAPACITY + LAMBDA_INVOCATION_ARENA_CAPACITY +
                         LAMBDA_RUNTIME_HTTP_CLIENT_RESPONSE_BUFFER_SIZE + XZ_MEMORY_LIMIT + 1 * 1024 * 1024),
                    aggregate_data);

static Arena *arena;
static const HttpClient *client;

typedef struct {
    time_t start;
    time_t end;
    int year;
    int month;
} TimeWindow;

static TimeWindow get_last_month_time_window(struct tm tm) {
    tm.tm_mon--;  // If 0, timegm automatically changes it to 11 and decrements the year
    tm.tm_mday = 1;
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    const time_t month_start = timegm(&tm);

    const int year = tm.tm_year + 1900;
    const int month = tm.tm_mon + 1;

    tm.tm_mon++;
    const time_t next_month_start = timegm(&tm);

    return (TimeWindow){month_start, next_month_start, year, month};
}

static int get_last_year(const struct tm tm) { return tm.tm_year - 1 + 1900; }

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

static String get_month_key(const String device, const int year, const int month) {
    return nts_create_formatted(arena, SV_FMT "/%d/%d.kk.xz", SV_ARG(device), year, month);
}

static String get_year_key(const String device, const int year) {
    return nts_create_formatted(arena, SV_FMT "/%d.kk.xz", SV_ARG(device), year);
}

typedef struct {
    lzma_stream stream;
    u8 *out;
} Compressor;

static int compressor_init(Compressor *compressor, u8 *out, const size_t out_max_size) {
    lzma_stream stream = LZMA_STREAM_INIT;
    const lzma_ret ret = lzma_easy_encoder(&stream, XZ_LEVEL, LZMA_CHECK_CRC64);
    CHECK(ret != LZMA_OK, return 1, "Failed to initialize lzma encoder: %d", ret);
    stream.next_out = out;
    stream.avail_out = out_max_size;
    compressor->stream = stream;
    compressor->out = out;
    return 0;
}

static void compressor_free(Compressor *compressor) { lzma_end(&compressor->stream); }

static int compressor_run(Compressor *compressor, const u8 *in, const size_t in_size) {
    compressor->stream.next_in = in;
    compressor->stream.avail_in = in_size;
    if (lzma_code(&compressor->stream, LZMA_RUN) == LZMA_OK) return 0;
    compressor_free(compressor);
    return 1;
}

static int compressor_finish(Compressor *compressor) {
    while (true) {
        const lzma_ret ret = lzma_code(&compressor->stream, LZMA_FINISH);
        if (ret == LZMA_STREAM_END) break;
        CHECK(ret != LZMA_OK, compressor_free(compressor); return 1, "Unexpected LZMA code %d during LZMA_FINISH", ret);
    }
    compressor_free(compressor);
    return 0;
}

static int compress_buffer(const u8 *in, const size_t in_size, u8 *out, size_t *out_size, const size_t out_capacity) {
    Compressor compressor;
    if (compressor_init(&compressor, out, out_capacity)) return 1;
    if (compressor_run(&compressor, in, in_size)) return 1;
    if (compressor_finish(&compressor)) return 1;
    *out_size = compressor.stream.total_out;
    return 0;
}

static int uncompress_buffer(const u8 *in, const size_t in_size, u8 *out, size_t *out_size, const size_t out_capacity) {
    u64 memlimit = XZ_MEMORY_LIMIT;
    size_t in_pos = 0;
    const lzma_ret ret =
        lzma_stream_buffer_decode(&memlimit, 0, NULL, in, &in_pos, in_size, out, out_size, out_capacity);
    CHECK(ret != LZMA_OK, return 1, "LZMA decode failed: %d", ret);
    CHECK(in_pos != in_size, return 1, "LZMA decode failed: input data is %zu bytes, but processed %zu bytes", in_size,
          in_pos);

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
    u8 out[1 * 1024 * 1024];
    size_t out_size;
    if (compress_buffer(data, data_size, out, &out_size, sizeof(out))) return 1;

    const String key = get_month_key(device, time_window.year, time_window.month);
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

static int combine_months_in_s3(const String device, const int year) {
    u8 decode_buffer[1 * 1024 * 1024];

    u8 out[1 * 1024 * 1024];
    Compressor compressor;
    compressor_init(&compressor, out, sizeof(out));

    size_t decoded_bytes_total = 0;
    for (int month = 1; month <= 12; ++month) {
        const String key = get_month_key(device, year, month);

        LOG_INFO("Processing file: " SV_FMT, SV_ARG(key));

        const int code = s3_get_object(arena, client, nts_on_cstr("kuuki-aggregated-data"), key);
        if (code == 404) {
            LOG_WARN("File not found: " SV_FMT, SV_ARG(key));
            continue;
        }
        CHECK(code, goto error, "Failed to download: " SV_FMT, SV_ARG(key));

        size_t buffer_used = 0;
        if (uncompress_buffer(client->response_data->items, client->response_data->count, decode_buffer, &buffer_used,
                              sizeof(decode_buffer))) {
            goto error;
        }
        decoded_bytes_total += buffer_used;

        if (compressor_run(&compressor, decode_buffer, buffer_used)) return 1;
    }

    if (compressor_finish(&compressor)) return 1;

    if (decoded_bytes_total == 0) {
        LOG_WARN("Found no data for device: " SV_FMT, SV_ARG(device));
        return 0;
    }

    const String key = get_year_key(device, year);
    const S3PutObjectRequest put_object_request = {
        .bucket = nts_on_cstr("kuuki-aggregated-data"),
        .key = key,
        .data = out,
        .data_size = compressor.stream.total_out,
        .storage_class = OPTIONAL(nts_on_cstr("STANDARD_IA")),
    };

    LOG_INFO("Starting upload: " SV_FMT, SV_ARG(key));
    CHECK(s3_put_object(arena, client, put_object_request), return 1, "Failed to upload");
    LOG_INFO("Completed upload");

    return 0;
error:
    compressor_free(&compressor);
    return 1;
}

LambdaResponse failure_response() { return lambda_failed("UnexpectedError", nts_on_cstr("UnexpectedError")); }

LambdaResponse failure_response_msg(const char *str) { return lambda_failed("UnexpectedError", nts_on_cstr(str)); }

LambdaResponse handler(Arena *global_arena, Arena *invocation_arena, const HttpClient *http_client,
                       const JsonValue *event) {
    arena = invocation_arena;
    client = http_client;

    if (event->type != JSON_OBJECT) return failure_response_msg("Input was not a JSON object");

    const String *frequency = jsonobj_get_string_s(&event->object, "frequency");
    if (!frequency) return failure_response_msg("Missing frequency");

    const String *schedule_time_string = jsonobj_get_string_s(&event->object, "scheduledTime");
    if (!schedule_time_string) return failure_response_msg("Missing scheduledTime");

    struct tm tm = {0};
    if (6 != sscanf(schedule_time_string->items, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
                    &tm.tm_min, &tm.tm_sec)) {
        return failure_response_msg("Failed to parse scheduledTime");
    }
    tm.tm_year -= 1900;
    tm.tm_mon--;  // tm_mon starts at 0

    if (nts_equals(*frequency, nts_on_cstr("monthly"))) {
        const TimeWindow time_window = get_last_month_time_window(tm);

        StringArray devices = {0};
        if (get_devices_by_user(&devices, "adam")) return failure_response();
        LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);

        for (int i = 0; i < devices.count; ++i) {
            LOG_INFO("Processing device: " SV_FMT, SV_ARG(devices.items[i]));
            const size_t arena_mark = arena->count;
            if (load_from_table_to_s3(devices.items[i], time_window)) return failure_response();
            LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);
            arena->count = arena_mark;
        }
    } else if (nts_equals(*frequency, nts_on_cstr("yearly"))) {
        const int last_year = get_last_year(tm);

        StringArray devices = {0};
        if (get_devices_by_user(&devices, "adam")) return failure_response();
        LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);

        for (int i = 0; i < devices.count; ++i) {
            LOG_INFO("Processing device: " SV_FMT, SV_ARG(devices.items[i]));
            const size_t arena_mark = arena->count;
            if (combine_months_in_s3(devices.items[i], last_year)) return failure_response();
            LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);
            arena->count = arena_mark;
        }
    } else {
        return failure_response_msg("frequency not recognized");
    }

    LOG_INFO("arena used %zu/%zu bytes", arena->count, arena->capacity);
    return lambda_ok(json_string(nts_on_cstr("OK")));
}
