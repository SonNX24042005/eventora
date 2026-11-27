#include "eventora/protocol/protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool is_upper_ident_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static bool is_lower_key_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

static bool is_valid_upper_ident(const char *s, size_t len) {
    if (s == NULL || len == 0U) {
        return false;
    }
    unsigned char first = (unsigned char)s[0];
    if (first < 'A' || first > 'Z') {
        return false;
    }
    for (size_t i = 1U; i < len; i++) {
        if (!is_upper_ident_char((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static bool is_valid_push_name(const char *s, size_t len) {
    if (s == NULL || len < 6U || memcmp(s, "PUSH_", 5U) != 0) {
        return false;
    }
    return is_valid_upper_ident(s + 5U, len - 5U);
}

static bool is_valid_key(const char *s, size_t len) {
    if (s == NULL || len == 0U) {
        return false;
    }
    for (size_t i = 0U; i < len; i++) {
        if (!is_lower_key_char((unsigned char)s[i])) {
            return false;
        }
    }
    return true;
}

static bool parse_3digit_code(const char *s, size_t len, int *out_code) {
    if (s == NULL || len != 3U) {
        return false;
    }
    for (size_t i = 0U; i < 3U; i++) {
        if ((unsigned char)s[i] < '0' || (unsigned char)s[i] > '9') {
            return false;
        }
    }
    *out_code = (s[0] - '0') * 100 + (s[1] - '0') * 10 + (s[2] - '0');
    return true;
}

static bool is_valid_response_code(int code) {
    return (code >= 200 && code <= 299) ||
           (code >= 400 && code <= 499) ||
           (code >= 500 && code <= 599);
}

static size_t utf8_next_seq_len(const uint8_t *b, size_t rem) {
    uint8_t b0 = b[0];
    if (b0 <= 0x7FU) {
        return 1U;
    }
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
        if (rem < 2U) {
            return 0U;
        }
        return ((b[1] & 0xC0U) == 0x80U) ? 2U : 0U;
    }
    if (b0 >= 0xE0U && b0 <= 0xEFU) {
        if (rem < 3U) {
            return 0U;
        }
        uint8_t b1 = b[1];
        uint8_t b2 = b[2];
        if ((b2 & 0xC0U) != 0x80U) {
            return 0U;
        }
        if (b0 == 0xE0U) {
            return (b1 >= 0xA0U && b1 <= 0xBFU) ? 3U : 0U;
        }
        if (b0 == 0xEDU) {
            return (b1 >= 0x80U && b1 <= 0x9FU) ? 3U : 0U;
        }
        return ((b1 & 0xC0U) == 0x80U) ? 3U : 0U;
    }
    if (b0 >= 0xF0U && b0 <= 0xF4U) {
        if (rem < 4U) {
            return 0U;
        }
        uint8_t b1 = b[1];
        uint8_t b2 = b[2];
        uint8_t b3 = b[3];
        if ((b2 & 0xC0U) != 0x80U || (b3 & 0xC0U) != 0x80U) {
            return 0U;
        }
        if (b0 == 0xF0U) {
            return (b1 >= 0x90U && b1 <= 0xBFU) ? 4U : 0U;
        }
        if (b0 == 0xF4U) {
            return (b1 >= 0x80U && b1 <= 0x8FU) ? 4U : 0U;
        }
        return ((b1 & 0xC0U) == 0x80U) ? 4U : 0U;
    }
    return 0U;
}

static bool has_raw_control_char(const char *s, size_t len) {
    for (size_t i = 0U; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20U || c == 0x7FU) {
            return true;
        }
    }
    return false;
}

static bool is_allowed_encode_char(unsigned char c) {
    if (c == '\t' || c == '\n' || c == '\r') {
        return true;
    }
    return !(c < 0x20U || c == 0x7FU);
}

const char *eventora_protocol_version(void) {
    return EVENTORA_PROTOCOL_VERSION;
}

const char *eventora_frame_status_str(eventora_frame_status_t status) {
    switch (status) {
    case EVENTORA_FRAME_OK:
        return "OK";
    case EVENTORA_FRAME_INCOMPLETE:
        return "INCOMPLETE";
    case EVENTORA_FRAME_TOO_LARGE:
        return "FRAME_TOO_LARGE";
    case EVENTORA_FRAME_MALFORMED:
        return "MALFORMED_FRAME";
    default:
        return "UNKNOWN";
    }
}

bool eventora_utf8_validate(const char *s, size_t len) {
    return eventora_utf8_codepoint_count(s, len, NULL);
}

bool eventora_utf8_codepoint_count(const char *s, size_t len, size_t *out_count) {
    if (s == NULL) {
        if (len == 0U) {
            if (out_count != NULL) {
                *out_count = 0U;
            }
            return true;
        }
        return false;
    }

    const uint8_t *b = (const uint8_t *)s;
    size_t i = 0U;
    size_t count = 0U;
    while (i < len) {
        size_t seq = utf8_next_seq_len(b + i, len - i);
        if (seq == 0U) {
            return false;
        }
        i += seq;
        count++;
    }

    if (out_count != NULL) {
        *out_count = count;
    }
    return true;
}

bool eventora_text_is_single_line(const char *s, size_t len) {
    if (s == NULL) {
        return len == 0U;
    }
    for (size_t i = 0U; i < len; i++) {
        if (s[i] == '\r' || s[i] == '\n' || s[i] == '\t') {
            return false;
        }
    }
    return true;
}

static bool is_trim_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

void eventora_text_trim(const char *s, size_t len, const char **out_ptr, size_t *out_len) {
    if (s == NULL || len == 0U) {
        if (out_ptr != NULL) {
            *out_ptr = s;
        }
        if (out_len != NULL) {
            *out_len = 0U;
        }
        return;
    }

    size_t start = 0U;
    while (start < len && is_trim_ws(s[start])) {
        start++;
    }
    size_t end = len;
    while (end > start && is_trim_ws(s[end - 1U])) {
        end--;
    }

    if (out_ptr != NULL) {
        *out_ptr = s + start;
    }
    if (out_len != NULL) {
        *out_len = end - start;
    }
}

void eventora_frame_init(eventora_frame_t *frame) {
    if (frame == NULL) {
        return;
    }
    memset(frame, 0, sizeof(*frame));
    frame->fields = frame->inline_fields;
    frame->field_cap = EVENTORA_FRAME_INLINE_FIELDS;
}

void eventora_frame_reset(eventora_frame_t *frame) {
    if (frame == NULL) {
        return;
    }
    frame->kind = EVENTORA_FRAME_KIND_REQUEST;
    frame->status_code = 0;
    frame->head = NULL;
    frame->head_len = 0U;
    frame->field_count = 0U;
    frame->storage_len = 0U;
    if (frame->fields == NULL) {
        frame->fields = frame->inline_fields;
        frame->field_cap = EVENTORA_FRAME_INLINE_FIELDS;
    }
}

void eventora_frame_destroy(eventora_frame_t *frame) {
    if (frame == NULL) {
        return;
    }
    if (frame->fields != NULL && frame->fields != frame->inline_fields) {
        free(frame->fields);
    }
    free(frame->storage);
    memset(frame, 0, sizeof(*frame));
}

static bool frame_ensure_storage(eventora_frame_t *frame, size_t extra_bytes) {
    if (extra_bytes > SIZE_MAX - frame->storage_len) {
        return false;
    }
    size_t needed = frame->storage_len + extra_bytes;
    if (needed <= frame->storage_cap) {
        return true;
    }

    size_t new_cap = (frame->storage_cap > 0U) ? frame->storage_cap : 256U;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2U) {
            new_cap = needed;
            break;
        }
        new_cap *= 2U;
    }

    char *new_buf = (char *)malloc(new_cap);
    if (new_buf == NULL) {
        return false;
    }

    if (frame->storage != NULL && frame->storage_len > 0U) {
        memcpy(new_buf, frame->storage, frame->storage_len);
        const char *old_buf = frame->storage;
        if (frame->head != NULL) {
            frame->head = new_buf + (size_t)(frame->head - old_buf);
        }
        for (size_t i = 0U; i < frame->field_count; i++) {
            if (frame->fields[i].key != NULL) {
                frame->fields[i].key = new_buf + (size_t)(frame->fields[i].key - old_buf);
            }
            if (frame->fields[i].value != NULL) {
                frame->fields[i].value = new_buf + (size_t)(frame->fields[i].value - old_buf);
            }
        }
    }

    free(frame->storage);
    frame->storage = new_buf;
    frame->storage_cap = new_cap;
    return true;
}

static const char *frame_store_str(eventora_frame_t *frame, const char *s, size_t len) {
    if (!frame_ensure_storage(frame, len + 1U)) {
        return NULL;
    }
    char *dst = frame->storage + frame->storage_len;
    if (len > 0U) {
        memcpy(dst, s, len);
    }
    dst[len] = '\0';
    frame->storage_len += len + 1U;
    return dst;
}

static bool frame_ensure_field_slot(eventora_frame_t *frame) {
    if (frame->fields == NULL) {
        frame->fields = frame->inline_fields;
        frame->field_cap = EVENTORA_FRAME_INLINE_FIELDS;
    }
    if (frame->field_count < frame->field_cap) {
        return true;
    }
    size_t new_cap = frame->field_cap * 2U;
    eventora_field_t *new_arr = (eventora_field_t *)malloc(new_cap * sizeof(*new_arr));
    if (new_arr == NULL) {
        return false;
    }
    memcpy(new_arr, frame->fields, frame->field_count * sizeof(*new_arr));
    if (frame->fields != frame->inline_fields) {
        free(frame->fields);
    }
    frame->fields = new_arr;
    frame->field_cap = new_cap;
    return true;
}

bool eventora_frame_set_request(eventora_frame_t *frame, const char *command) {
    if (frame == NULL || command == NULL) {
        return false;
    }
    size_t cmd_len = strlen(command);
    if (!is_valid_upper_ident(command, cmd_len)) {
        return false;
    }
    eventora_frame_reset(frame);
    const char *stored = frame_store_str(frame, command, cmd_len);
    if (stored == NULL) {
        return false;
    }
    frame->kind = EVENTORA_FRAME_KIND_REQUEST;
    frame->status_code = 0;
    frame->head = stored;
    frame->head_len = cmd_len;
    return true;
}

bool eventora_frame_set_response(eventora_frame_t *frame, int status_code, const char *reason) {
    if (frame == NULL || reason == NULL || !is_valid_response_code(status_code)) {
        return false;
    }
    size_t reason_len = strlen(reason);
    if (!is_valid_upper_ident(reason, reason_len)) {
        return false;
    }
    eventora_frame_reset(frame);
    const char *stored = frame_store_str(frame, reason, reason_len);
    if (stored == NULL) {
        return false;
    }
    frame->kind = EVENTORA_FRAME_KIND_RESPONSE;
    frame->status_code = status_code;
    frame->head = stored;
    frame->head_len = reason_len;
    return true;
}

bool eventora_frame_set_item(eventora_frame_t *frame) {
    if (frame == NULL) {
        return false;
    }
    eventora_frame_reset(frame);
    const char *stored = frame_store_str(frame, "ITEM", 4U);
    if (stored == NULL) {
        return false;
    }
    frame->kind = EVENTORA_FRAME_KIND_ITEM;
    frame->status_code = 0;
    frame->head = stored;
    frame->head_len = 4U;
    return true;
}

bool eventora_frame_set_push(eventora_frame_t *frame, int push_code, const char *push_name) {
    if (frame == NULL || push_name == NULL || push_code < 100 || push_code > 199) {
        return false;
    }
    size_t name_len = strlen(push_name);
    if (!is_valid_push_name(push_name, name_len)) {
        return false;
    }
    eventora_frame_reset(frame);
    const char *stored = frame_store_str(frame, push_name, name_len);
    if (stored == NULL) {
        return false;
    }
    frame->kind = EVENTORA_FRAME_KIND_PUSH;
    frame->status_code = push_code;
    frame->head = stored;
    frame->head_len = name_len;
    return true;
}

bool eventora_frame_add_field(eventora_frame_t *frame, const char *key, const char *value) {
    if (value == NULL) {
        return false;
    }
    return eventora_frame_add_field_n(frame, key, value, strlen(value));
}

bool eventora_frame_add_field_n(eventora_frame_t *frame,
                                const char *key,
                                const char *value,
                                size_t value_len) {
    if (frame == NULL || key == NULL || (value == NULL && value_len > 0U)) {
        return false;
    }
    size_t key_len = strlen(key);
    if (key_len == 0U) {
        return false;
    }
    if (!frame_ensure_field_slot(frame)) {
        return false;
    }
    if (value_len > SIZE_MAX - key_len - 2U ||
        !frame_ensure_storage(frame, key_len + value_len + 2U)) {
        return false;
    }

    const char *stored_key = frame_store_str(frame, key, key_len);
    const char *stored_val = frame_store_str(frame, (value != NULL) ? value : "", value_len);

    eventora_field_t *slot = &frame->fields[frame->field_count++];
    slot->key = stored_key;
    slot->key_len = key_len;
    slot->value = stored_val;
    slot->value_len = value_len;
    return true;
}

const eventora_field_t *eventora_frame_find_field(const eventora_frame_t *frame, const char *key) {
    if (frame == NULL || key == NULL) {
        return NULL;
    }
    size_t key_len = strlen(key);
    for (size_t i = 0U; i < frame->field_count; i++) {
        if (frame->fields[i].key_len == key_len &&
            memcmp(frame->fields[i].key, key, key_len) == 0) {
            return &frame->fields[i];
        }
    }
    return NULL;
}

bool eventora_frame_validate_allowed_keys(const eventora_frame_t *frame,
                                          const char *const *allowed_keys,
                                          size_t allowed_count,
                                          const char **out_unknown_key) {
    if (out_unknown_key != NULL) {
        *out_unknown_key = NULL;
    }
    if (frame == NULL) {
        return false;
    }
    for (size_t i = 0U; i < frame->field_count; i++) {
        bool found = false;
        for (size_t j = 0U; j < allowed_count; j++) {
            if (allowed_keys[j] != NULL &&
                strlen(allowed_keys[j]) == frame->fields[i].key_len &&
                memcmp(allowed_keys[j], frame->fields[i].key, frame->fields[i].key_len) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (out_unknown_key != NULL) {
                *out_unknown_key = frame->fields[i].key;
            }
            return false;
        }
    }
    return true;
}

static size_t find_unescaped_pipe(const char *s, size_t start, size_t len) {
    size_t i = start;
    while (i < len) {
        if (s[i] == '\\') {
            if (i + 1U < len) {
                i += 2U;
                continue;
            }
            return len;
        }
        if (s[i] == '|') {
            return i;
        }
        i++;
    }
    return len;
}

static bool unescape_value(const char *src, size_t src_len, char *dst, size_t *out_len) {
    size_t pos = 0U;
    for (size_t i = 0U; i < src_len; i++) {
        char c = src[i];
        if (c == '\\') {
            if (i + 1U >= src_len) {
                return false;
            }
            char esc = src[++i];
            switch (esc) {
            case '\\':
                dst[pos++] = '\\';
                break;
            case '|':
                dst[pos++] = '|';
                break;
            case 'r':
                dst[pos++] = '\r';
                break;
            case 'n':
                dst[pos++] = '\n';
                break;
            case 't':
                dst[pos++] = '\t';
                break;
            default:
                return false;
            }
        } else {
            dst[pos++] = c;
        }
    }
    dst[pos] = '\0';
    *out_len = pos;
    return true;
}

typedef enum decode_mode {
    DECODE_ANY = 0,
    DECODE_REQUEST_ONLY = 1,
    DECODE_SERVER_MSG_ONLY = 2
} decode_mode_t;

static eventora_frame_status_t frame_decode_internal(const char *line,
                                                     size_t len,
                                                     decode_mode_t mode,
                                                     eventora_frame_t *out_frame) {
    if (line == NULL || out_frame == NULL || len == 0U) {
        return EVENTORA_FRAME_MALFORMED;
    }
    if (len >= EVENTORA_MAX_FRAME_SIZE) {
        return EVENTORA_FRAME_TOO_LARGE;
    }
    if (has_raw_control_char(line, len) || !eventora_utf8_validate(line, len)) {
        return EVENTORA_FRAME_MALFORMED;
    }

    eventora_frame_reset(out_frame);
    /* Đặt trước đủ bộ nhớ cho toàn bộ chuỗi đã giải mã để con trỏ không bị dời */
    if (!frame_ensure_storage(out_frame, len + 2U)) {
        return EVENTORA_FRAME_MALFORMED;
    }

    size_t seg0_end = find_unescaped_pipe(line, 0U, len);
    if (seg0_end == 0U) {
        return EVENTORA_FRAME_MALFORMED;
    }

    size_t pos = seg0_end;
    unsigned char first = (unsigned char)line[0];
    if (first >= '0' && first <= '9') {
        if (mode == DECODE_REQUEST_ONLY) {
            return EVENTORA_FRAME_MALFORMED;
        }
        int code = 0;
        if (!parse_3digit_code(line, seg0_end, &code)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        if (pos >= len) {
            return EVENTORA_FRAME_MALFORMED;
        }

        size_t seg1_start = pos + 1U;
        size_t seg1_end = find_unescaped_pipe(line, seg1_start, len);
        size_t seg1_len = seg1_end - seg1_start;
        if (code >= 100 && code <= 199) {
            if (!is_valid_push_name(line + seg1_start, seg1_len)) {
                return EVENTORA_FRAME_MALFORMED;
            }
            out_frame->kind = EVENTORA_FRAME_KIND_PUSH;
        } else if (is_valid_response_code(code)) {
            if (!is_valid_upper_ident(line + seg1_start, seg1_len)) {
                return EVENTORA_FRAME_MALFORMED;
            }
            out_frame->kind = EVENTORA_FRAME_KIND_RESPONSE;
        } else {
            return EVENTORA_FRAME_MALFORMED;
        }

        out_frame->status_code = code;
        out_frame->head = frame_store_str(out_frame, line + seg1_start, seg1_len);
        out_frame->head_len = seg1_len;
        pos = seg1_end;
    } else {
        if (!is_valid_upper_ident(line, seg0_end)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        bool is_item = (seg0_end == 4U && memcmp(line, "ITEM", 4U) == 0);
        if (mode == DECODE_SERVER_MSG_ONLY && !is_item) {
            return EVENTORA_FRAME_MALFORMED;
        }
        if (mode != DECODE_REQUEST_ONLY && is_item) {
            out_frame->kind = EVENTORA_FRAME_KIND_ITEM;
        } else {
            out_frame->kind = EVENTORA_FRAME_KIND_REQUEST;
        }
        out_frame->status_code = 0;
        out_frame->head = frame_store_str(out_frame, line, seg0_end);
        out_frame->head_len = seg0_end;
    }

    while (pos < len) {
        size_t seg_start = pos + 1U;
        if (seg_start >= len) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }
        size_t seg_end = find_unescaped_pipe(line, seg_start, len);
        size_t seg_len = seg_end - seg_start;
        if (seg_len == 0U) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }

        const char *seg = line + seg_start;
        const char *eq = (const char *)memchr(seg, '=', seg_len);
        if (eq == NULL || eq == seg) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }

        size_t key_len = (size_t)(eq - seg);
        if (!is_valid_key(seg, key_len)) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }

        for (size_t i = 0U; i < out_frame->field_count; i++) {
            if (out_frame->fields[i].key_len == key_len &&
                memcmp(out_frame->fields[i].key, seg, key_len) == 0) {
                eventora_frame_reset(out_frame);
                return EVENTORA_FRAME_MALFORMED;
            }
        }

        if (!frame_ensure_field_slot(out_frame)) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }

        const char *stored_key = frame_store_str(out_frame, seg, key_len);
        const char *wire_val = eq + 1;
        size_t wire_val_len = seg_len - key_len - 1U;
        if (!frame_ensure_storage(out_frame, wire_val_len + 1U)) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }

        char *val_dst = out_frame->storage + out_frame->storage_len;
        size_t val_len = 0U;
        if (!unescape_value(wire_val, wire_val_len, val_dst, &val_len)) {
            eventora_frame_reset(out_frame);
            return EVENTORA_FRAME_MALFORMED;
        }
        out_frame->storage_len += val_len + 1U;

        eventora_field_t *slot = &out_frame->fields[out_frame->field_count++];
        slot->key = stored_key;
        slot->key_len = key_len;
        slot->value = val_dst;
        slot->value_len = val_len;
        pos = seg_end;
    }

    return EVENTORA_FRAME_OK;
}

eventora_frame_status_t eventora_frame_decode(const char *line,
                                              size_t len,
                                              eventora_frame_t *out_frame) {
    return frame_decode_internal(line, len, DECODE_ANY, out_frame);
}

eventora_frame_status_t eventora_frame_decode_request(const char *line,
                                                      size_t len,
                                                      eventora_frame_t *out_frame) {
    return frame_decode_internal(line, len, DECODE_REQUEST_ONLY, out_frame);
}

eventora_frame_status_t eventora_frame_decode_server_msg(const char *line,
                                                         size_t len,
                                                         eventora_frame_t *out_frame) {
    return frame_decode_internal(line, len, DECODE_SERVER_MSG_ONLY, out_frame);
}

static bool append_out_bytes(char *out_buf,
                             size_t out_cap,
                             size_t *pos,
                             const char *src,
                             size_t len) {
    if (len > EVENTORA_MAX_FRAME_SIZE - *pos) {
        return false;
    }
    if (*pos + len > out_cap) {
        return false;
    }
    if (len > 0U) {
        memcpy(out_buf + *pos, src, len);
        *pos += len;
    }
    return true;
}

eventora_frame_status_t eventora_frame_encode(const eventora_frame_t *frame,
                                              eventora_eol_t eol,
                                              char *out_buf,
                                              size_t out_cap,
                                              size_t *out_len) {
    if (frame == NULL || out_buf == NULL || out_cap == 0U) {
        return EVENTORA_FRAME_MALFORMED;
    }

    char head_buf[256];
    size_t head_bytes = 0U;

    switch (frame->kind) {
    case EVENTORA_FRAME_KIND_REQUEST:
        if (!is_valid_upper_ident(frame->head, frame->head_len)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        break;
    case EVENTORA_FRAME_KIND_RESPONSE:
        if (!is_valid_response_code(frame->status_code) ||
            !is_valid_upper_ident(frame->head, frame->head_len)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        break;
    case EVENTORA_FRAME_KIND_ITEM:
        if (frame->head_len != 4U || memcmp(frame->head, "ITEM", 4U) != 0) {
            return EVENTORA_FRAME_MALFORMED;
        }
        break;
    case EVENTORA_FRAME_KIND_PUSH:
        if (frame->status_code < 100 || frame->status_code > 199 ||
            !is_valid_push_name(frame->head, frame->head_len)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        break;
    default:
        return EVENTORA_FRAME_MALFORMED;
    }

    size_t pos = 0U;
    if (frame->kind == EVENTORA_FRAME_KIND_RESPONSE || frame->kind == EVENTORA_FRAME_KIND_PUSH) {
        int n = snprintf(head_buf, sizeof(head_buf), "%03d|", frame->status_code);
        if (n != 4) {
            return EVENTORA_FRAME_MALFORMED;
        }
        head_bytes = (size_t)n;
        if (!append_out_bytes(out_buf, out_cap, &pos, head_buf, head_bytes)) {
            return EVENTORA_FRAME_TOO_LARGE;
        }
    }
    if (!append_out_bytes(out_buf, out_cap, &pos, frame->head, frame->head_len)) {
        return EVENTORA_FRAME_TOO_LARGE;
    }

    for (size_t i = 0U; i < frame->field_count; i++) {
        const eventora_field_t *f = &frame->fields[i];
        if (!is_valid_key(f->key, f->key_len)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        for (size_t j = 0U; j < i; j++) {
            if (frame->fields[j].key_len == f->key_len &&
                memcmp(frame->fields[j].key, f->key, f->key_len) == 0) {
                return EVENTORA_FRAME_MALFORMED;
            }
        }
        if (f->value == NULL && f->value_len > 0U) {
            return EVENTORA_FRAME_MALFORMED;
        }
        if (!eventora_utf8_validate(f->value, f->value_len)) {
            return EVENTORA_FRAME_MALFORMED;
        }
        for (size_t k = 0U; k < f->value_len; k++) {
            if (!is_allowed_encode_char((unsigned char)f->value[k])) {
                return EVENTORA_FRAME_MALFORMED;
            }
        }

        if (!append_out_bytes(out_buf, out_cap, &pos, "|", 1U) ||
            !append_out_bytes(out_buf, out_cap, &pos, f->key, f->key_len) ||
            !append_out_bytes(out_buf, out_cap, &pos, "=", 1U)) {
            return EVENTORA_FRAME_TOO_LARGE;
        }

        for (size_t k = 0U; k < f->value_len; k++) {
            char ch = f->value[k];
            const char *esc = NULL;
            size_t esc_len = 1U;
            switch (ch) {
            case '\\':
                esc = "\\\\";
                esc_len = 2U;
                break;
            case '|':
                esc = "\\|";
                esc_len = 2U;
                break;
            case '\r':
                esc = "\\r";
                esc_len = 2U;
                break;
            case '\n':
                esc = "\\n";
                esc_len = 2U;
                break;
            case '\t':
                esc = "\\t";
                esc_len = 2U;
                break;
            default:
                esc = &ch;
                esc_len = 1U;
                break;
            }
            if (!append_out_bytes(out_buf, out_cap, &pos, esc, esc_len)) {
                return EVENTORA_FRAME_TOO_LARGE;
            }
        }
    }

    const char *eol_str = (eol == EVENTORA_EOL_LF) ? "\n" : "\r\n";
    size_t eol_len = (eol == EVENTORA_EOL_LF) ? 1U : 2U;
    if (!append_out_bytes(out_buf, out_cap, &pos, eol_str, eol_len)) {
        return EVENTORA_FRAME_TOO_LARGE;
    }

    if (pos < out_cap) {
        out_buf[pos] = '\0';
    }
    if (out_len != NULL) {
        *out_len = pos;
    }
    return EVENTORA_FRAME_OK;
}
