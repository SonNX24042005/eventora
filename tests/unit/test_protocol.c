#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "eventora/common/config.h"
#include "eventora/protocol/protocol.h"
#include "test_framework.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/socket.h>
#include <unistd.h>
#endif

typedef struct mock_send_state {
    uint8_t sent[131072];
    size_t sent_len;
    size_t max_chunk;
    int eintr_countdown;
    bool inject_eagain_after_first;
    bool eagain_fired;
    bool fail_with_zero;
    int fail_errno;
    int calls;
} mock_send_state_t;

static int64_t mock_send_fn(void *ctx, const void *data, size_t len, int *out_errno) {
    mock_send_state_t *st = (mock_send_state_t *)ctx;
    st->calls++;

    if (st->eintr_countdown > 0) {
        st->eintr_countdown--;
        *out_errno = EINTR;
        return -1;
    }
    if (st->inject_eagain_after_first && st->sent_len > 0U && !st->eagain_fired) {
        st->eagain_fired = true;
        *out_errno = EAGAIN;
        return -1;
    }
    if (st->fail_with_zero) {
        *out_errno = 0;
        return 0;
    }
    if (st->fail_errno != 0) {
        *out_errno = st->fail_errno;
        return -1;
    }

    size_t n = len;
    if (st->max_chunk > 0U && n > st->max_chunk) {
        n = st->max_chunk;
    }
    if (st->sent_len + n <= sizeof(st->sent)) {
        memcpy(st->sent + st->sent_len, data, n);
    }
    st->sent_len += n;
    return (int64_t)n;
}

static void feed_and_collect_frames(const uint8_t *stream,
                                    size_t stream_len,
                                    size_t chunk_mode,
                                    char out_lines[][256],
                                    size_t *out_count,
                                    size_t max_out) {
    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);

    size_t offset = 0U;
    size_t count = 0U;
    uint32_t rng = 0x12345678U;

    while (offset < stream_len) {
        size_t step = chunk_mode;
        if (chunk_mode == 0U) {
            rng = rng * 1664525U + 1013904223U;
            step = (size_t)((rng % 17U) + 1U);
        }
        if (step > stream_len - offset) {
            step = stream_len - offset;
        }

        size_t pushed = eventora_rx_buf_push(&rx, stream + offset, step);
        offset += pushed;

        for (;;) {
            char line[EVENTORA_MAX_FRAME_SIZE];
            size_t line_len = 0U;
            eventora_frame_status_t st =
                eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len);
            if (st == EVENTORA_FRAME_INCOMPLETE) {
                break;
            }
            if (st == EVENTORA_FRAME_OK && count < max_out) {
                snprintf(out_lines[count], sizeof(out_lines[count]), "%.*s", (int)line_len, line);
                count++;
            }
        }
    }

    *out_count = count;
}

EV_TEST(test_protocol_version_and_status_strings) {
    EV_ASSERT_EQ_STR(eventora_protocol_version(), "eventora/1");
    EV_ASSERT_EQ_STR(eventora_frame_status_str(EVENTORA_FRAME_OK), "OK");
    EV_ASSERT_EQ_STR(eventora_frame_status_str(EVENTORA_FRAME_INCOMPLETE), "INCOMPLETE");
    EV_ASSERT_EQ_STR(eventora_frame_status_str(EVENTORA_FRAME_TOO_LARGE), "FRAME_TOO_LARGE");
    EV_ASSERT_EQ_STR(eventora_frame_status_str(EVENTORA_FRAME_MALFORMED), "MALFORMED_FRAME");
    EV_ASSERT_EQ_STR(eventora_frame_status_str((eventora_frame_status_t)99), "UNKNOWN");
}

EV_TEST(test_rx_buf_fragmentation_1_2_random_bytes) {
    const char *stream =
        "PING\n"
        "LOGIN|username=an_nguyen|password=MatKhau#2026\r\n"
        "CREATE_EVENT|title=Họp lớp \\| K68|description=Dòng 1\\nDòng 2\n"
        "QUIT\r\n";
    const char *expected[4] = {
        "PING",
        "LOGIN|username=an_nguyen|password=MatKhau#2026",
        "CREATE_EVENT|title=Họp lớp \\| K68|description=Dòng 1\\nDòng 2",
        "QUIT"
    };

    size_t modes[3] = {1U, 2U, 0U}; /* 1 byte, 2 byte, và ngẫu nhiên */
    for (size_t m = 0U; m < 3U; m++) {
        char got[8][256];
        size_t count = 0U;
        feed_and_collect_frames((const uint8_t *)stream, strlen(stream), modes[m], got, &count, 8U);
        EV_ASSERT_EQ_UINT(count, 4U);
        for (size_t i = 0U; i < 4U; i++) {
            EV_ASSERT_EQ_STR(got[i], expected[i]);
        }
    }

    /* Kiểm tra đường ghi trực tiếp kiểu recv() vào write_ptr + commit */
    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&rx), 0U);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_avail(&rx), EVENTORA_MAX_FRAME_SIZE);
    EV_ASSERT_FALSE(eventora_rx_buf_has_line(&rx));
    EV_ASSERT_FALSE(eventora_rx_buf_commit(&rx, EVENTORA_MAX_FRAME_SIZE + 1U));

    uint8_t *wp = eventora_rx_buf_write_ptr(&rx);
    EV_ASSERT_TRUE(wp != NULL);
    memcpy(wp, "PI", 2U);
    EV_ASSERT_TRUE(eventora_rx_buf_commit(&rx, 2U));
    EV_ASSERT_FALSE(eventora_rx_buf_has_line(&rx));

    char line[64];
    size_t line_len = 0U;
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_INCOMPLETE);

    wp = eventora_rx_buf_write_ptr(&rx);
    memcpy(wp, "NG\r\n", 4U);
    EV_ASSERT_TRUE(eventora_rx_buf_commit(&rx, 4U));
    EV_ASSERT_TRUE(eventora_rx_buf_has_line(&rx));
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_UINT(line_len, 4U);
    EV_ASSERT_EQ_STR(line, "PING");
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&rx), 0U);

    eventora_rx_buf_reset(&rx);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(NULL), 0U);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_avail(NULL), 0U);
    EV_ASSERT_TRUE(eventora_rx_buf_write_ptr(NULL) == NULL);
    EV_ASSERT_FALSE(eventora_rx_buf_has_line(NULL));
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(NULL, "a", 1U), 0U);
}

EV_TEST(test_rx_buf_coalesced_100_frames_fifo) {
    /* Ghép 100 bản tin hợp lệ (~85 KiB > 64 KiB) trong một lần đọc duy nhất */
    size_t stream_cap = 128U * 1024U;
    char *stream = (char *)malloc(stream_cap);
    EV_ASSERT_TRUE(stream != NULL);

    char pad[760];
    memset(pad, 'x', sizeof(pad) - 1U);
    pad[sizeof(pad) - 1U] = '\0';

    size_t stream_len = 0U;
    for (int i = 0; i < 100; i++) {
        int n = snprintf(stream + stream_len,
                         stream_cap - stream_len,
                         "CREATE_EVENT|seq=%d|title=Sự kiện %d|description=%s%s",
                         i,
                         i,
                         pad,
                         (i % 2 == 0) ? "\r\n" : "\n");
        EV_ASSERT_TRUE(n > 0);
        stream_len += (size_t)n;
    }

    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    eventora_frame_t frame;
    eventora_frame_init(&frame);

    size_t offset = 0U;
    int extracted = 0;
    while (offset < stream_len) {
        size_t pushed = eventora_rx_buf_push(&rx, stream + offset, stream_len - offset);
        EV_ASSERT_TRUE(pushed > 0U);
        offset += pushed;

        for (;;) {
            char line[EVENTORA_MAX_FRAME_SIZE];
            size_t line_len = 0U;
            eventora_frame_status_t st =
                eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len);
            if (st == EVENTORA_FRAME_INCOMPLETE) {
                break;
            }
            EV_ASSERT_EQ_INT(st, EVENTORA_FRAME_OK);
            EV_ASSERT_EQ_INT(eventora_frame_decode_request(line, line_len, &frame),
                             EVENTORA_FRAME_OK);
            EV_ASSERT_EQ_STR(frame.head, "CREATE_EVENT");

            const eventora_field_t *f_seq = eventora_frame_find_field(&frame, "seq");
            EV_ASSERT_TRUE(f_seq != NULL);
            char exp_seq[16];
            snprintf(exp_seq, sizeof(exp_seq), "%d", extracted);
            EV_ASSERT_EQ_STR(f_seq->value, exp_seq);
            extracted++;
        }
    }

    EV_ASSERT_EQ_INT(extracted, 100);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&rx), 0U);

    eventora_frame_destroy(&frame);
    free(stream);
}

EV_TEST(test_frame_size_boundary_65536_vs_65537) {
    uint8_t *buf = (uint8_t *)malloc(EVENTORA_MAX_FRAME_SIZE + 16U);
    char *line = (char *)malloc(EVENTORA_MAX_FRAME_SIZE + 16U);
    EV_ASSERT_TRUE(buf != NULL && line != NULL);

    /* 1) Đúng 65.536 byte kể cả '\n': "CMD|k=" (6) + 65529 'a' + "\n" (1) = 65536 */
    memcpy(buf, "CMD|k=", 6U);
    memset(buf + 6U, 'a', EVENTORA_MAX_FRAME_SIZE - 7U);
    buf[EVENTORA_MAX_FRAME_SIZE - 1U] = '\n';

    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, buf, EVENTORA_MAX_FRAME_SIZE),
                      EVENTORA_MAX_FRAME_SIZE);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_avail(&rx), 0U);
    EV_ASSERT_TRUE(eventora_rx_buf_write_ptr(&rx) == NULL);

    size_t line_len = 0U;
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, EVENTORA_MAX_FRAME_SIZE, &line_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_UINT(line_len, EVENTORA_MAX_FRAME_SIZE - 1U);

    eventora_frame_t frame;
    eventora_frame_init(&frame);
    EV_ASSERT_EQ_INT(eventora_frame_decode_request(line, line_len, &frame), EVENTORA_FRAME_OK);
    const eventora_field_t *fk = eventora_frame_find_field(&frame, "k");
    EV_ASSERT_TRUE(fk != NULL);
    EV_ASSERT_EQ_UINT(fk->value_len, EVENTORA_MAX_FRAME_SIZE - 7U);

    /* 2) Đúng 65.536 byte với "\r\n" kèm thêm "PING\n" phía sau */
    buf[EVENTORA_MAX_FRAME_SIZE - 2U] = '\r';
    buf[EVENTORA_MAX_FRAME_SIZE - 1U] = '\n';
    memcpy(buf + EVENTORA_MAX_FRAME_SIZE, "PING\n", 5U);

    size_t off = eventora_rx_buf_push(&rx, buf, EVENTORA_MAX_FRAME_SIZE + 5U);
    EV_ASSERT_EQ_UINT(off, EVENTORA_MAX_FRAME_SIZE);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, EVENTORA_MAX_FRAME_SIZE, &line_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_UINT(line_len, EVENTORA_MAX_FRAME_SIZE - 2U);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, buf + off, 5U), 5U);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, EVENTORA_MAX_FRAME_SIZE, &line_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_STR(line, "PING");

    /* 3) 65.536 byte không có '\n' (tức dòng >= 65.537 byte) -> FRAME_TOO_LARGE */
    memset(buf, 'A', EVENTORA_MAX_FRAME_SIZE);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, buf, EVENTORA_MAX_FRAME_SIZE),
                      EVENTORA_MAX_FRAME_SIZE);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, EVENTORA_MAX_FRAME_SIZE, &line_len),
                     EVENTORA_FRAME_TOO_LARGE);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&rx), 0U);

    /* 4) out_cap quá nhỏ ở pop_line và encode vượt MAX_FRAME_SIZE */
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, "PING\n", 5U), 5U);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, 4U, &line_len), EVENTORA_FRAME_TOO_LARGE);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, 16U, &line_len), EVENTORA_FRAME_OK);

    EV_ASSERT_EQ_INT(eventora_frame_decode("PING", EVENTORA_MAX_FRAME_SIZE, &frame),
                     EVENTORA_FRAME_TOO_LARGE);

    memset(line, 'z', EVENTORA_MAX_FRAME_SIZE - 5U);
    line[EVENTORA_MAX_FRAME_SIZE - 5U] = '\0';
    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "CMD"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "k", line));
    size_t wire_len = 0U;
    EV_ASSERT_EQ_INT(
        eventora_frame_encode(&frame, EVENTORA_EOL_CRLF, (char *)buf, EVENTORA_MAX_FRAME_SIZE, &wire_len),
        EVENTORA_FRAME_TOO_LARGE);

    eventora_frame_destroy(&frame);
    free(line);
    free(buf);
}

EV_TEST(test_escape_unescape_roundtrip_and_text_helpers) {
    const char *orig_title = "Sự kiện | C++ & \\ đường truyền = ok";
    const char *orig_desc = "Dòng 1\r\nDòng 2\tTab | gạch chéo \\ và =";

    eventora_frame_t enc;
    eventora_frame_init(&enc);
    EV_ASSERT_TRUE(eventora_frame_set_request(&enc, "CREATE_EVENT"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&enc, "title", orig_title));
    EV_ASSERT_TRUE(eventora_frame_add_field(&enc, "description", orig_desc));
    EV_ASSERT_TRUE(eventora_frame_add_field(&enc, "email", ""));

    char wire[4096];
    size_t wire_len = 0U;
    EV_ASSERT_EQ_INT(eventora_frame_encode(&enc, EVENTORA_EOL_CRLF, wire, sizeof(wire), &wire_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_TRUE(wire_len >= 2U);
    EV_ASSERT_EQ_INT(wire[wire_len - 2U], '\r');
    EV_ASSERT_EQ_INT(wire[wire_len - 1U], '\n');

    /* Nạp vào rx_buf để giả lập luồng TCP thật rồi giải mã lại */
    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, wire, wire_len), wire_len);

    char line[4096];
    size_t line_len = 0U;
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_OK);

    eventora_frame_t dec;
    eventora_frame_init(&dec);
    EV_ASSERT_EQ_INT(eventora_frame_decode_request(line, line_len, &dec), EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_STR(dec.head, "CREATE_EVENT");
    EV_ASSERT_EQ_UINT(dec.field_count, 3U);

    const eventora_field_t *f_title = eventora_frame_find_field(&dec, "title");
    const eventora_field_t *f_desc = eventora_frame_find_field(&dec, "description");
    const eventora_field_t *f_email = eventora_frame_find_field(&dec, "email");
    EV_ASSERT_TRUE(f_title != NULL && f_desc != NULL && f_email != NULL);
    EV_ASSERT_EQ_STR(f_title->value, orig_title);
    EV_ASSERT_EQ_STR(f_desc->value, orig_desc);
    EV_ASSERT_EQ_STR(f_email->value, "");
    EV_ASSERT_EQ_UINT(f_email->value_len, 0U);
    EV_ASSERT_TRUE(eventora_frame_find_field(&dec, "missing") == NULL);

    /* Dấu \ chẵn trước | phải tách trường; dấu \ lẻ trước | nằm trong giá trị */
    const char *even_slash = "CMD|a=foo\\\\|b=bar\\|baz\\\\\\|qux";
    EV_ASSERT_EQ_INT(eventora_frame_decode(even_slash, strlen(even_slash), &dec),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_STR(eventora_frame_find_field(&dec, "a")->value, "foo\\");
    EV_ASSERT_EQ_STR(eventora_frame_find_field(&dec, "b")->value, "bar|baz\\|qux");

    /* Kiểm tra một dòng vs đa dòng, trim và đếm Unicode code point */
    EV_ASSERT_TRUE(eventora_text_is_single_line("Nguyễn An", strlen("Nguyễn An")));
    EV_ASSERT_FALSE(eventora_text_is_single_line("a\nb", 3U));
    EV_ASSERT_FALSE(eventora_text_is_single_line("a\rb", 3U));
    EV_ASSERT_FALSE(eventora_text_is_single_line("a\tb", 3U));
    EV_ASSERT_TRUE(eventora_text_is_single_line(NULL, 0U));

    const char *trimmed = NULL;
    size_t trimmed_len = 0U;
    const char *raw_ws = " \t\r\n Nguyễn An \n\t ";
    eventora_text_trim(raw_ws, strlen(raw_ws), &trimmed, &trimmed_len);
    EV_ASSERT_EQ_UINT(trimmed_len, strlen("Nguyễn An"));
    EV_ASSERT_EQ_INT(memcmp(trimmed, "Nguyễn An", trimmed_len), 0);
    eventora_text_trim("   ", 3U, &trimmed, &trimmed_len);
    EV_ASSERT_EQ_UINT(trimmed_len, 0U);
    eventora_text_trim(NULL, 0U, &trimmed, &trimmed_len);
    EV_ASSERT_EQ_UINT(trimmed_len, 0U);

    size_t cp = 0U;
    EV_ASSERT_TRUE(eventora_utf8_codepoint_count("Nguyễn An", strlen("Nguyễn An"), &cp));
    EV_ASSERT_EQ_UINT(cp, 9U);
    const char *emoji = "ệ\xF0\x9F\x98\x80";
    EV_ASSERT_TRUE(eventora_utf8_codepoint_count(emoji, strlen(emoji), &cp));
    EV_ASSERT_EQ_UINT(cp, 2U);
    EV_ASSERT_TRUE(eventora_utf8_codepoint_count(NULL, 0U, &cp));
    EV_ASSERT_EQ_UINT(cp, 0U);
    EV_ASSERT_FALSE(eventora_utf8_codepoint_count(NULL, 1U, &cp));

    eventora_frame_destroy(&enc);
    eventora_frame_destroy(&dec);
}

EV_TEST(test_malformed_frames_and_key_validation) {
    /* 1) Dòng rỗng "\n" và "\r\n" trả MALFORMED nhưng vẫn giữ luồng cho dòng tiếp theo */
    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    const char *empty_then_ping = "\n\r\nPING\n";
    EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&rx, empty_then_ping, strlen(empty_then_ping)),
                      strlen(empty_then_ping));

    char line[128];
    size_t line_len = 0U;
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_STR(line, "PING");

    /* 2) Kiểm tra các ca khung hỏng ở tầng giải mã */
    eventora_frame_t frame;
    eventora_frame_init(&frame);

    const char *bad_cases[] = {
        "CMD|k=\xFF",                  /* UTF-8 byte 0xFF */
        "CMD|k=\xC0\xAF",              /* Overlong 2-byte */
        "CMD|k=\xE0\x80\xAF",          /* Overlong 3-byte */
        "CMD|k=\xED\xA0\x80",          /* UTF-16 surrogate */
        "CMD|k=\xF0\x80\x80\x80",      /* Overlong 4-byte */
        "CMD|k=\xF4\x90\x80\x80",      /* > U+10FFFF */
        "CMD|k=\xC2",                  /* Truncated 2-byte */
        "CMD|k=\xE1\xBB",              /* Truncated 3-byte */
        "CMD|k=\xF0\x9F\x98",          /* Truncated 4-byte */
        "CMD|k=\xE1\x41\x87",          /* Bad continuation */
        "CMD|k=\xF1\x80\x41\x80",      /* Bad 4-byte continuation */
        "CMD|k=a\x07" "b",             /* Raw BEL control char */
        "CMD|k=a\x7F" "b",             /* Raw DEL control char */
        "CMD|k=a\rb",                  /* Raw CR */
        "CMD|k=a\tb",                  /* Raw TAB */
        "CMD|k=bad\\a",                /* Escape lạ \a */
        "CMD|k=bad\\N",                /* Escape phân biệt hoa/thường \N */
        "CMD|k=trail\\",               /* Dấu \ ở cuối */
        "CMD|no_equals",               /* Thiếu dấu = */
        "CMD|=no_key",                 /* Khóa rỗng */
        "CMD|Key=upper",               /* Khóa viết hoa */
        "CMD|bad-key=dash",            /* Khóa có dấu - */
        "CMD|a=1|a=2",                 /* Trùng khóa */
        "CMD|",                        /* Dấu | thừa cuối dòng */
        "CMD||a=1",                    /* Đoạn rỗng giữa || */
        "|a=1",                        /* Thiếu đầu dòng */
        "ping",                        /* Lệnh chữ thường */
        "300|WEIRD",                   /* Mã trạng thái không hợp lệ */
        "200",                         /* Thiếu reason code */
        "200|bad_reason",              /* Reason chữ thường */
        "101|NOT_PUSH_PREFIX",         /* Tên push không bắt đầu bằng PUSH_ */
        "101|PUSH_",                   /* Tên push rỗng phần sau */
        "12A|PUSH_OK"                  /* Mã push không phải 3 chữ số */
    };
    for (size_t i = 0U; i < sizeof(bad_cases) / sizeof(bad_cases[0]); i++) {
        EV_ASSERT_EQ_INT(eventora_frame_decode(bad_cases[i], strlen(bad_cases[i]), &frame),
                         EVENTORA_FRAME_MALFORMED);
    }

    /* Byte 0x00 nhúng giữa khung */
    const char nul_frame[] = "CMD|k=a\0b";
    EV_ASSERT_EQ_INT(eventora_frame_decode(nul_frame, sizeof(nul_frame) - 1U, &frame),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_frame_decode("", 0U, &frame), EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_frame_decode(NULL, 4U, &frame), EVENTORA_FRAME_MALFORMED);

    /* Phân biệt chế độ decode_request vs decode_server_msg */
    EV_ASSERT_EQ_INT(eventora_frame_decode_request("200|OK", 6U, &frame),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_frame_decode_request("101|PUSH_FRIEND_REQ", 19U, &frame),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_frame_decode_server_msg("PING", 4U, &frame),
                     EVENTORA_FRAME_MALFORMED);
    EV_ASSERT_EQ_INT(eventora_frame_decode_request("ITEM|id=1", 9U, &frame), EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_INT(frame.kind, EVENTORA_FRAME_KIND_REQUEST);
    EV_ASSERT_EQ_INT(eventora_frame_decode_server_msg("ITEM|id=1", 9U, &frame), EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_INT(frame.kind, EVENTORA_FRAME_KIND_ITEM);

    /* Kiểm tra khóa lạ và vượt 16 trường (inline -> heap + mở rộng storage) */
    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "LOGIN"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "username", "an_nguyen"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "bogus", "123"));
    const char *const allowed[] = {"username", "password"};
    const char *unknown_key = NULL;
    EV_ASSERT_FALSE(eventora_frame_validate_allowed_keys(&frame, allowed, 2U, &unknown_key));
    EV_ASSERT_EQ_STR(unknown_key, "bogus");

    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "BIG"));
    for (int i = 0; i < 24; i++) {
        char k[16];
        char v[64];
        snprintf(k, sizeof(k), "k_%d", i);
        snprintf(v, sizeof(v), "value_payload_for_index_%d_xxxxxxxxxxxxxxxxxxxx", i);
        EV_ASSERT_TRUE(eventora_frame_add_field(&frame, k, v));
    }
    char big_wire[4096];
    size_t big_len = 0U;
    EV_ASSERT_EQ_INT(eventora_frame_encode(&frame, EVENTORA_EOL_LF, big_wire, sizeof(big_wire), &big_len),
                     EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_INT(big_wire[big_len - 1U], '\n');
    EV_ASSERT_EQ_INT(eventora_frame_decode(big_wire, big_len - 1U, &frame), EVENTORA_FRAME_OK);
    EV_ASSERT_EQ_UINT(frame.field_count, 24U);
    EV_ASSERT_EQ_STR(eventora_frame_find_field(&frame, "k_23")->value,
                     "value_payload_for_index_23_xxxxxxxxxxxxxxxxxxxx");

    /* Kiểm tra đầu vào encode không hợp lệ */
    EV_ASSERT_FALSE(eventora_frame_set_request(&frame, "bad"));
    EV_ASSERT_FALSE(eventora_frame_set_response(&frame, 300, "REDIRECT"));
    EV_ASSERT_FALSE(eventora_frame_set_push(&frame, 200, "PUSH_NO"));
    EV_ASSERT_FALSE(eventora_frame_set_push(&frame, 101, "NO_PREFIX"));
    EV_ASSERT_FALSE(eventora_frame_add_field(&frame, NULL, "x"));
    EV_ASSERT_FALSE(eventora_frame_add_field(&frame, "k", NULL));
    EV_ASSERT_FALSE(eventora_frame_add_field(&frame, "", "x"));

    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "CMD"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "BadKey", "1"));
    EV_ASSERT_EQ_INT(eventora_frame_encode(&frame, EVENTORA_EOL_CRLF, big_wire, sizeof(big_wire), &big_len),
                     EVENTORA_FRAME_MALFORMED);

    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "CMD"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "k", "1"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "k", "2"));
    EV_ASSERT_EQ_INT(eventora_frame_encode(&frame, EVENTORA_EOL_CRLF, big_wire, sizeof(big_wire), &big_len),
                     EVENTORA_FRAME_MALFORMED);

    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "CMD"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "k", "\xFF"));
    EV_ASSERT_EQ_INT(eventora_frame_encode(&frame, EVENTORA_EOL_CRLF, big_wire, sizeof(big_wire), &big_len),
                     EVENTORA_FRAME_MALFORMED);

    EV_ASSERT_TRUE(eventora_frame_set_request(&frame, "CMD"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&frame, "k", "a\x01" "b"));
    EV_ASSERT_EQ_INT(eventora_frame_encode(&frame, EVENTORA_EOL_CRLF, big_wire, sizeof(big_wire), &big_len),
                     EVENTORA_FRAME_MALFORMED);

    eventora_frame_destroy(&frame);
}

EV_TEST(test_list_block_and_interleaved_push_frames) {
    eventora_frame_t list_frames[3];
    for (size_t i = 0U; i < 3U; i++) {
        eventora_frame_init(&list_frames[i]);
    }
    EV_ASSERT_TRUE(eventora_frame_set_response(&list_frames[0], 200, "OK"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[0], "total", "2"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[0], "page", "1"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[0], "page_size", "20"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[0], "count", "2"));

    EV_ASSERT_TRUE(eventora_frame_set_item(&list_frames[1]));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[1], "user_id", "7"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[1], "username", "binh_tran"));

    EV_ASSERT_TRUE(eventora_frame_set_item(&list_frames[2]));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[2], "user_id", "9"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&list_frames[2], "username", "chi_le"));

    eventora_frame_t push_frame;
    eventora_frame_init(&push_frame);
    EV_ASSERT_TRUE(eventora_frame_set_push(&push_frame, 101, "PUSH_FRIEND_REQ"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&push_frame, "request_id", "40"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&push_frame, "username", "dung_pham"));
    EV_ASSERT_TRUE(eventora_frame_add_field(&push_frame, "message", "Kết bạn | nhé"));

    eventora_frame_t pong_frame;
    eventora_frame_init(&pong_frame);
    EV_ASSERT_TRUE(eventora_frame_set_response(&pong_frame, 200, "PONG"));

    eventora_tx_buf_t tx;
    eventora_tx_buf_init(&tx, 0U);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frames(&tx, list_frames, 3U, EVENTORA_EOL_CRLF),
                     EVENTORA_TX_OK);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frame(&tx, &push_frame, EVENTORA_EOL_CRLF),
                     EVENTORA_TX_OK);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frame(&tx, &pong_frame, EVENTORA_EOL_CRLF),
                     EVENTORA_TX_OK);

    mock_send_state_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.max_chunk = 5U;
    ms.eintr_countdown = 1;
    ms.inject_eagain_after_first = true;

    int err = 0;
    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_with_fn(&tx, mock_send_fn, &ms, &err),
                     EVENTORA_TX_FLUSH_WOULDBLOCK);
    EV_ASSERT_TRUE(eventora_tx_buf_len(&tx) > 0U);

    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_with_fn(&tx, mock_send_fn, &ms, &err),
                     EVENTORA_TX_FLUSH_DONE);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 0U);

    /* Phía client nhận từng mảnh 3 byte và tách đủ 5 khung (OK, ITEM, ITEM, 101 PUSH, PONG) */
    eventora_rx_buf_t rx;
    eventora_rx_buf_init(&rx);
    eventora_frame_t dec;
    eventora_frame_init(&dec);

    int kinds[5] = {0};
    int codes[5] = {0};
    size_t idx = 0U;
    size_t off = 0U;
    while (off < ms.sent_len) {
        size_t step = (ms.sent_len - off < 3U) ? (ms.sent_len - off) : 3U;
        off += eventora_rx_buf_push(&rx, ms.sent + off, step);
        for (;;) {
            char line[EVENTORA_MAX_FRAME_SIZE];
            size_t line_len = 0U;
            eventora_frame_status_t st =
                eventora_rx_buf_pop_line(&rx, line, sizeof(line), &line_len);
            if (st == EVENTORA_FRAME_INCOMPLETE) {
                break;
            }
            EV_ASSERT_EQ_INT(st, EVENTORA_FRAME_OK);
            EV_ASSERT_EQ_INT(eventora_frame_decode_server_msg(line, line_len, &dec),
                             EVENTORA_FRAME_OK);
            EV_ASSERT_TRUE(idx < 5U);
            kinds[idx] = (int)dec.kind;
            codes[idx] = dec.status_code;
            idx++;
        }
    }

    EV_ASSERT_EQ_UINT(idx, 5U);
    EV_ASSERT_EQ_INT(kinds[0], EVENTORA_FRAME_KIND_RESPONSE);
    EV_ASSERT_EQ_INT(codes[0], 200);
    EV_ASSERT_EQ_INT(kinds[1], EVENTORA_FRAME_KIND_ITEM);
    EV_ASSERT_EQ_INT(kinds[2], EVENTORA_FRAME_KIND_ITEM);
    EV_ASSERT_EQ_INT(kinds[3], EVENTORA_FRAME_KIND_PUSH);
    EV_ASSERT_EQ_INT(codes[3], 101);
    EV_ASSERT_EQ_INT(kinds[4], EVENTORA_FRAME_KIND_RESPONSE);
    EV_ASSERT_EQ_INT(codes[4], 200);

    for (size_t i = 0U; i < 3U; i++) {
        eventora_frame_destroy(&list_frames[i]);
    }
    eventora_frame_destroy(&push_frame);
    eventora_frame_destroy(&pong_frame);
    eventora_frame_destroy(&dec);
    eventora_tx_buf_destroy(&tx);
}

EV_TEST(test_tx_buf_atomic_overflow_and_errors) {
    eventora_tx_buf_t tx;
    eventora_tx_buf_init(&tx, 64U);

    char block40[40];
    memset(block40, 'A', sizeof(block40));
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, block40, sizeof(block40)), EVENTORA_TX_OK);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 40U);

    /* Ghi 30 byte sẽ vượt max_size = 64 -> hủy nguyên tử, giữ nguyên 40 byte */
    char block30[30];
    memset(block30, 'B', sizeof(block30));
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, block30, sizeof(block30)),
                     EVENTORA_TX_ERR_OVERFLOW);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 40U);

    /* Đọc bớt 30 byte rồi ghi thêm 45 byte để kiểm tra memmove/compact */
    eventora_tx_buf_consume(&tx, 30U);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 10U);
    char block45[45];
    memset(block45, 'C', sizeof(block45));
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, block45, sizeof(block45)), EVENTORA_TX_OK);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 55U);

    /* append_frames nguyên tử: khung 1 vừa nhưng khung 2 làm tràn -> hủy cả khối */
    eventora_frame_t pair[2];
    eventora_frame_init(&pair[0]);
    eventora_frame_init(&pair[1]);
    EV_ASSERT_TRUE(eventora_frame_set_response(&pair[0], 200, "PONG")); /* 10 byte */
    EV_ASSERT_TRUE(eventora_frame_set_response(&pair[1], 200, "PONG")); /* 10 byte -> 55+20 > 64 */
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frames(&tx, pair, 2U, EVENTORA_EOL_CRLF),
                     EVENTORA_TX_ERR_OVERFLOW);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&tx), 55U);

    /* Kiểm tra lỗi flush */
    mock_send_state_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.fail_with_zero = true;
    int err = 0;
    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_with_fn(&tx, mock_send_fn, &ms, &err),
                     EVENTORA_TX_FLUSH_ERROR);
    EV_ASSERT_EQ_INT(err, EPIPE);

    ms.fail_with_zero = false;
    ms.fail_errno = ECONNRESET;
    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_with_fn(&tx, mock_send_fn, &ms, &err),
                     EVENTORA_TX_FLUSH_ERROR);
    EV_ASSERT_EQ_INT(err, ECONNRESET);

    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_with_fn(NULL, mock_send_fn, &ms, &err),
                     EVENTORA_TX_FLUSH_ERROR);
    EV_ASSERT_EQ_INT(err, EINVAL);

    EV_ASSERT_EQ_INT(eventora_tx_buf_append(NULL, "a", 1U), EVENTORA_TX_ERR_INVALID);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, NULL, 1U), EVENTORA_TX_ERR_INVALID);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, NULL, 0U), EVENTORA_TX_OK);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frames(&tx, NULL, 0U, EVENTORA_EOL_LF),
                     EVENTORA_TX_OK);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append_frames(&tx, NULL, 1U, EVENTORA_EOL_LF),
                     EVENTORA_TX_ERR_INVALID);

    eventora_frame_destroy(&pair[0]);
    eventora_frame_destroy(&pair[1]);
    eventora_tx_buf_destroy(&tx);
}

EV_TEST(test_send_all_blocking_and_socketpair) {
    int err = 0;
    EV_ASSERT_TRUE(eventora_send_all_with_fn(NULL, 0U, NULL, NULL, &err));
    EV_ASSERT_EQ_INT(err, 0);
    EV_ASSERT_FALSE(eventora_send_all_with_fn(NULL, 5U, mock_send_fn, NULL, &err));
    EV_ASSERT_EQ_INT(err, EINVAL);

    char payload[256];
    for (size_t i = 0U; i < sizeof(payload); i++) {
        payload[i] = (char)('A' + (i % 26U));
    }

    /* Gửi nhỏ giọt 7 byte/lần + 2 lần EINTR -> phải gửi trọn 256 byte */
    mock_send_state_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.max_chunk = 7U;
    ms.eintr_countdown = 2;
    EV_ASSERT_TRUE(eventora_send_all_with_fn(payload, sizeof(payload), mock_send_fn, &ms, &err));
    EV_ASSERT_EQ_UINT(ms.sent_len, sizeof(payload));
    EV_ASSERT_EQ_INT(memcmp(ms.sent, payload, sizeof(payload)), 0);

    /* Lỗi socket EPIPE và đóng kết nối (0 byte) */
    memset(&ms, 0, sizeof(ms));
    ms.fail_errno = EPIPE;
    EV_ASSERT_FALSE(eventora_send_all_with_fn(payload, sizeof(payload), mock_send_fn, &ms, &err));
    EV_ASSERT_EQ_INT(err, EPIPE);

    memset(&ms, 0, sizeof(ms));
    ms.fail_with_zero = true;
    EV_ASSERT_FALSE(eventora_send_all_with_fn(payload, sizeof(payload), mock_send_fn, &ms, &err));
    EV_ASSERT_EQ_INT(err, EPIPE);

#ifndef _WIN32
    int fds[2] = {-1, -1};
    EV_ASSERT_EQ_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), 0);

    const char *msg = "LOGIN|username=an_nguyen|password=MatKhau#2026\r\n";
    size_t msg_len = strlen(msg);
    EV_ASSERT_TRUE(eventora_send_all(fds[0], msg, msg_len, &err));

    eventora_tx_buf_t tx;
    eventora_tx_buf_init(&tx, 0U);
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&tx, "PING\r\n", 6U), EVENTORA_TX_OK);
    EV_ASSERT_EQ_INT(eventora_tx_buf_flush_fd(&tx, fds[0], &err), EVENTORA_TX_FLUSH_DONE);
    eventora_tx_buf_destroy(&tx);

    char recv_buf[256];
    size_t total = 0U;
    while (total < msg_len + 6U) {
        ssize_t n = recv(fds[1], recv_buf + total, sizeof(recv_buf) - total, 0);
        EV_ASSERT_TRUE(n > 0);
        total += (size_t)n;
    }
    recv_buf[total] = '\0';
    EV_ASSERT_EQ_STR(recv_buf, "LOGIN|username=an_nguyen|password=MatKhau#2026\r\nPING\r\n");

    close(fds[0]);
    close(fds[1]);
#else
    EV_ASSERT_FALSE(eventora_send_all(-1, payload, 4U, &err));
    EV_ASSERT_EQ_INT(err, ENOSYS);
#endif
}

int main(void) {
    EV_RUN_TEST(test_protocol_version_and_status_strings);
    EV_RUN_TEST(test_rx_buf_fragmentation_1_2_random_bytes);
    EV_RUN_TEST(test_rx_buf_coalesced_100_frames_fifo);
    EV_RUN_TEST(test_frame_size_boundary_65536_vs_65537);
    EV_RUN_TEST(test_escape_unescape_roundtrip_and_text_helpers);
    EV_RUN_TEST(test_malformed_frames_and_key_validation);
    EV_RUN_TEST(test_list_block_and_interleaved_push_frames);
    EV_RUN_TEST(test_tx_buf_atomic_overflow_and_errors);
    EV_RUN_TEST(test_send_all_blocking_and_socketpair);
    EV_TEST_SUMMARY();
}
