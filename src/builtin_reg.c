#include "builtin_reg.h"
#include "check_int.h"
#include <string.h>

TypeRef TY_ANY_SLICE = {.name = "Slice", .arg0 = NULL, .arg1 = NULL};
static TypeRef TY_LIST_BYTES = {.name = "List", .arg0 = &TY_BYTES, .arg1 = NULL};

#define M_R MODE_READ
#define M_I MODE_INOUT
#define M_T MODE_TAKE
#define F_FALL BF_FALLIBLE
#define F_BLK BF_BLOCKS_WHEN
#define F_FB (BF_FALLIBLE | BF_BLOCKS_WHEN)
#define F_POLY BF_POLY
#define F_APP BF_APPEND_ONLY
#define F_IV BF_HAS_IV
#define F_ALI BF_ALIAS_ARG1

static const BuiltinSpec BUILTIN_SPECS[] = {
    {"print_int", 0u, 0u, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"div_checked", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"rem_checked", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"div_floor", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"div_ceil", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"div_exact", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"add_checked", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"sub_checked", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"mul_checked", 0u, F_FALL, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"div_unchecked", EFF_PANIC, 0u, 2u, {M_R, M_R}, &TY_INT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"panic", EFF_PANIC, 0u, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"int_to_float", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_INT}, NULL, 0, 0},
    {"float_from_bits", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_INT}, NULL, 0, 0},
    {"float_to_int", 0u, F_FALL, 1u, {M_R}, &TY_INT, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_is_nan", 0u, 0u, 1u, {M_R}, &TY_BOOL, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_is_finite", 0u, 0u, 1u, {M_R}, &TY_BOOL, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_to_bits", 0u, 0u, 1u, {M_R}, &TY_INT, {&TY_FLOAT64}, NULL, 0, 0},
    {"print_float", 0u, 0u, 1u, {M_R}, &TY_UNIT, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_abs", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_sqrt", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_floor", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_ceil", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_trunc", 0u, 0u, 1u, {M_R}, &TY_FLOAT64, {&TY_FLOAT64}, NULL, 0, 0},
    {"float_min", 0u, 0u, 2u, {M_R, M_R}, &TY_FLOAT64, {&TY_FLOAT64, &TY_FLOAT64}, NULL, 0, 0},
    {"float_max", 0u, 0u, 2u, {M_R, M_R}, &TY_FLOAT64, {&TY_FLOAT64, &TY_FLOAT64}, NULL, 0, 0},
    {"float_fma", 0u, 0u, 3u, {M_R, M_R, M_R}, &TY_FLOAT64,
     {&TY_FLOAT64, &TY_FLOAT64, &TY_FLOAT64}, NULL, 0, 0},
    {"bytes_len", 0u, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTES}, NULL, 0, 16777216},
    {"bytes_print", 0u, 0u, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"bytes_push_byte", 0u, F_FALL | F_APP, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"bytes_byte_at", 0u, F_FALL | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_BYTES, &TY_INT}, NULL, 0, 255},
    {"bytes_eq", 0u, 0u, 2u, {M_R, M_R}, &TY_BOOL, {&TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"bytes_append", 0u, F_FALL | F_APP, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"bytes_append_int", 0u, F_FALL | F_APP, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"bytes_from_slice", 0u, F_FALL, 1u, {M_R}, &TY_BYTES, {&TY_ANY_SLICE}, NULL, 0, 0},
    {"bytes_clone", 0u, F_FALL, 1u, {M_R}, &TY_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"buf_new", 0u, F_FALL, 1u, {M_R}, &TY_BYTEBUF, {&TY_INT}, NULL, 0, 0},
    {"buf_free", 0u, 0u, 1u, {M_T}, &TY_UNIT, {&TY_BYTEBUF}, "ByteBuf", 0, 0},
    {"buf_len", 0u, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTEBUF}, NULL, 0, 16777216},
    {"buf_cap", 0u, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTEBUF}, NULL, 0, 16777216},
    {"buf_clear", 0u, 0u, 1u, {M_I}, &TY_UNIT, {&TY_BYTEBUF}, NULL, 0, 0},
    {"buf_consume_front", 0u, F_FALL, 2u, {M_I, M_R}, &TY_UNIT, {&TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"buf_byte_at", 0u, F_FALL | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_BYTEBUF, &TY_INT}, NULL, 0, 255},
    {"buf_push_byte", 0u, F_FALL | F_APP | F_ALI, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"buf_append_bytes", 0u, F_FALL | F_APP | F_ALI, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTEBUF, &TY_BYTES}, NULL, 0, 0},
    {"buf_append_slice", 0u, F_FALL | F_APP | F_ALI, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTEBUF, &TY_ANY_SLICE}, NULL, 0, 0},
    {"buf_append_int", 0u, F_FALL | F_APP | F_ALI, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"buf_append_float", 0u, F_FALL | F_ALI, 2u, {M_I, M_R}, &TY_UNIT,
     {&TY_BYTEBUF, &TY_FLOAT64}, NULL, 0, 0},
    {"slice_len", 0u, F_IV, 1u, {M_R}, &TY_INT, {&TY_ANY_SLICE}, NULL, 0, 16777216},
    {"slice_print", 0u, 0u, 1u, {M_R}, &TY_UNIT, {&TY_ANY_SLICE}, NULL, 0, 0},
    {"slice_byte_at", 0u, F_FALL | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_ANY_SLICE, &TY_INT}, NULL, 0, 255},
    {"slice_eq", 0u, 0u, 2u, {M_R, M_R}, &TY_BOOL, {&TY_ANY_SLICE, &TY_ANY_SLICE}, NULL, 0, 0},
    {"slice_ct_eq", 0u, 0u, 2u, {M_R, M_R}, &TY_BOOL, {&TY_ANY_SLICE, &TY_ANY_SLICE}, NULL, 0, 0},
    {"slice_eq_bytes", 0u, 0u, 2u, {M_R, M_R}, &TY_BOOL, {&TY_ANY_SLICE, &TY_BYTES}, NULL, 0, 0},
    {"slice_find_byte", 0u, F_FALL | F_IV, 3u, {M_R, M_R, M_R}, &TY_INT,
     {&TY_ANY_SLICE, &TY_INT, &TY_INT}, NULL, 0, 16777215},
    {"slice_parse_int", 0u, F_FALL, 1u, {M_R}, &TY_INT, {&TY_ANY_SLICE}, NULL, 0, 0},
    {"slice_parse_float", 0u, F_FALL, 1u, {M_R}, &TY_FLOAT64, {&TY_ANY_SLICE}, NULL, 0, 0},
    {"net_handler_kind", EFF_NET, F_BLK | F_IV, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 3},
    {"net_loopback_roundtrip", EFF_NET, F_FB, 1u, {M_R}, &TY_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"tcp_echo_roundtrip", EFF_NET, F_FB, 1u, {M_R}, &TY_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"tcp_listen", EFF_NET, F_FB, 1u, {M_R}, &TY_TCP_LISTENER, {&TY_INT}, NULL, 0, 0},
    {"tcp_listen_addr", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_TCP_LISTENER,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"tcp_local_port", EFF_NET, F_BLK | F_IV, 1u, {M_R}, &TY_INT,
     {&TY_TCP_LISTENER}, NULL, 0, 65535},
    {"tcp_accept", EFF_NET, F_FB, 1u, {M_R}, &TY_TCP_STREAM, {&TY_TCP_LISTENER}, NULL, 0, 0},
    {"tcp_accept_for", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_TCP_STREAM,
     {&TY_TCP_LISTENER, &TY_INT}, NULL, 0, 0},
    {"tcp_connect_local", EFF_NET, F_FB, 1u, {M_R}, &TY_TCP_STREAM, {&TY_INT}, NULL, 0, 0},
    {"tcp_connect", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_TCP_STREAM,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"tcp_send", EFF_NET, F_FB | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_TCP_STREAM, &TY_BYTES}, NULL, 0, 16777216},
    {"tcp_send_buf", EFF_NET, F_FB | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_TCP_STREAM, &TY_BYTEBUF}, NULL, 0, 16777216},
    {"tcp_recv", EFF_NET, F_FB, 1u, {M_R}, &TY_BYTES, {&TY_TCP_STREAM}, NULL, 0, 0},
    {"tcp_recv_buf", EFF_NET, F_FB | F_APP | F_IV, 3u, {M_R, M_I, M_R}, &TY_INT,
     {&TY_TCP_STREAM, &TY_BYTEBUF, &TY_INT}, NULL, 0, 16777216},
    {"tcp_set_timeout", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_UNIT,
     {&TY_TCP_STREAM, &TY_INT}, NULL, 0, 0},
    {"tcp_close_listener", EFF_NET, F_BLK, 1u, {M_T}, &TY_UNIT,
     {&TY_TCP_LISTENER}, "TcpListener", 0, 0},
    {"tcp_close_stream", EFF_NET, F_BLK, 1u, {M_T}, &TY_UNIT,
     {&TY_TCP_STREAM}, "TcpStream", 0, 0},
    {"udp_bind", EFF_NET, F_FB, 1u, {M_R}, &TY_UDP_SOCKET, {&TY_INT}, NULL, 0, 0},
    {"udp_bind_addr", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_UDP_SOCKET,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"udp_local_port", EFF_NET, F_BLK, 1u, {M_R}, &TY_INT, {&TY_UDP_SOCKET}, NULL, 0, 0},
    {"udp_send_to", EFF_NET, F_FB, 3u, {M_R, M_R, M_R}, &TY_INT,
     {&TY_UDP_SOCKET, &TY_INT, &TY_BYTEBUF}, NULL, 0, 0},
    {"udp_send_to_addr", EFF_NET, F_FB, 4u, {M_R, M_R, M_R, M_R}, &TY_INT,
     {&TY_UDP_SOCKET, &TY_BYTES, &TY_INT, &TY_BYTEBUF}, NULL, 0, 0},
    {"udp_recv_from_buf", EFF_NET, F_FB, 3u, {M_R, M_I, M_R}, &TY_UDP_PACKET,
     {&TY_UDP_SOCKET, &TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"udp_set_timeout", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_UNIT,
     {&TY_UDP_SOCKET, &TY_INT}, NULL, 0, 0},
    {"udp_close", EFF_NET, F_BLK, 1u, {M_T}, &TY_UNIT, {&TY_UDP_SOCKET}, "UdpSocket", 0, 0},
    {"dns_resolve", EFF_NET, F_FB, 1u, {M_R}, &TY_LIST_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"unix_listen", EFF_NET, F_FB, 1u, {M_R}, &TY_UNIX_LISTENER, {&TY_BYTES}, NULL, 0, 0},
    {"unix_accept", EFF_NET, F_FB, 1u, {M_R}, &TY_UNIX_STREAM, {&TY_UNIX_LISTENER}, NULL, 0, 0},
    {"unix_connect", EFF_NET, F_FB, 1u, {M_R}, &TY_UNIX_STREAM, {&TY_BYTES}, NULL, 0, 0},
    {"unix_send_buf", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_INT,
     {&TY_UNIX_STREAM, &TY_BYTEBUF}, NULL, 0, 0},
    {"unix_recv_buf", EFF_NET, F_FB, 3u, {M_R, M_I, M_R}, &TY_INT,
     {&TY_UNIX_STREAM, &TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"unix_set_timeout", EFF_NET, F_FB, 2u, {M_R, M_R}, &TY_UNIT,
     {&TY_UNIX_STREAM, &TY_INT}, NULL, 0, 0},
    {"unix_close_listener", EFF_NET, F_BLK, 1u, {M_T}, &TY_UNIT,
     {&TY_UNIX_LISTENER}, "UnixListener", 0, 0},
    {"unix_close_stream", EFF_NET, F_BLK, 1u, {M_T}, &TY_UNIT,
     {&TY_UNIX_STREAM}, "UnixStream", 0, 0},
    {"file_write", EFF_FILES, F_FB | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_BYTES, &TY_BYTES}, NULL, 0, 16777216},
    {"file_read", EFF_FILES, F_FB, 1u, {M_R}, &TY_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"file_sync", EFF_FILES, F_FB, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"file_read_buf", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_BYTEBUF,
     {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"file_write_buf", EFF_FILES, F_FB | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_BYTES, &TY_BYTEBUF}, NULL, 0, 16777216},
    {"file_append_buf", EFF_FILES, F_FB | F_IV, 2u, {M_R, M_R}, &TY_INT,
     {&TY_BYTES, &TY_BYTEBUF}, NULL, 0, 16777216},
    {"file_rename", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_UNIT,
     {&TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"file_remove", EFF_FILES, F_FB, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"file_exists", EFF_FILES, F_BLK, 1u, {M_R}, &TY_BOOL, {&TY_BYTES}, NULL, 0, 0},
    {"file_open", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_FILE, {&TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"file_read_chunk", EFF_FILES, F_FB, 3u, {M_R, M_I, M_R}, &TY_INT,
     {&TY_FILE, &TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"file_write_chunk", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_INT,
     {&TY_FILE, &TY_BYTEBUF}, NULL, 0, 0},
    {"file_seek", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_INT, {&TY_FILE, &TY_INT}, NULL, 0, 0},
    {"file_size", EFF_FILES, F_FB, 1u, {M_R}, &TY_INT, {&TY_FILE}, NULL, 0, 0},
    {"file_sync_fd", EFF_FILES, F_FB, 1u, {M_R}, &TY_UNIT, {&TY_FILE}, NULL, 0, 0},
    {"file_close", EFF_FILES, F_BLK, 1u, {M_T}, &TY_UNIT, {&TY_FILE}, "File", 0, 0},
    {"file_stat", EFF_FILES, F_FB, 1u, {M_R}, &TY_FILE_STAT, {&TY_BYTES}, NULL, 0, 0},
    {"dir_create", EFF_FILES, F_FB, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"dir_temp", EFF_FILES, F_FB, 0u, {0}, &TY_BYTES, {NULL}, NULL, 0, 0},
    {"dir_remove", EFF_FILES, F_FB, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"dir_list", EFF_FILES, F_FB, 1u, {M_R}, &TY_LIST_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"dir_open", EFF_FILES, F_FB, 1u, {M_R}, &TY_DIR, {&TY_BYTES}, NULL, 0, 0},
    {"dir_open_file", EFF_FILES, F_FB, 3u, {M_R, M_R, M_R}, &TY_FILE,
     {&TY_DIR, &TY_BYTES, &TY_INT}, NULL, 0, 0},
    {"dir_stat", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_FILE_STAT,
     {&TY_DIR, &TY_BYTES}, NULL, 0, 0},
    {"dir_list_dir", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_LIST_BYTES,
     {&TY_DIR, &TY_BYTES}, NULL, 0, 0},
    {"dir_create_sub", EFF_FILES, F_FB, 2u, {M_R, M_R}, &TY_UNIT,
     {&TY_DIR, &TY_BYTES}, NULL, 0, 0},
    {"dir_close", EFF_FILES, F_BLK, 1u, {M_T}, &TY_UNIT, {&TY_DIR}, "Dir", 0, 0},
    {"clock_now_ms", EFF_CLOCK, F_IV, 0u, {0}, &TY_INT, {NULL}, NULL, 0, INT64_MAX},
    {"clock_tick", EFF_CLOCK, 0u, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"clock_wall_ms", EFF_CLOCK, 0u, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 0},
    {"clock_sleep_ms", EFF_CLOCK, F_BLK, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"env_get", EFF_ENV, F_FALL, 1u, {M_R}, &TY_BYTES, {&TY_BYTES}, NULL, 0, 0},
    {"env_mock_set", EFF_ENV, 0u, 2u, {M_R, M_R}, &TY_UNIT, {&TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"process_id", EFF_ENV, 0u, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 0},
    {"args_count", EFF_ENV, F_IV, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 2147483647},
    {"args_get", EFF_ENV, F_FALL, 1u, {M_R}, &TY_BYTES, {&TY_INT}, NULL, 0, 0},
    {"stdio_write", EFF_STDIO, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTES}, NULL, -1, 16777216},
    {"stdio_write_raw", EFF_STDIO, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTES}, NULL, -1, 16777216},
    {"stdio_write_err", EFF_STDIO, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTES}, NULL, -1, 16777216},
    {"stdio_write_err_raw", EFF_STDIO, F_IV, 1u, {M_R}, &TY_INT, {&TY_BYTES}, NULL, -1, 16777216},
    {"stdio_mock_len", EFF_STDIO, F_IV, 0u, {0}, &TY_INT, {NULL}, NULL, 0, INT64_MAX},
    {"stdio_read_line", EFF_STDIO, F_FB, 2u, {M_I, M_R}, &TY_INT,
     {&TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"stdio_mock_push_input", EFF_STDIO, 0u, 1u, {M_R}, &TY_UNIT, {&TY_BYTES}, NULL, 0, 0},
    {"entropy_fill", EFF_ENTROPY, F_FALL, 2u, {M_I, M_R}, &TY_INT,
     {&TY_BYTEBUF, &TY_INT}, NULL, 0, 0},
    {"entropy_u64", EFF_ENTROPY, 0u, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 0},
    {"entropy_mock_seed", EFF_ENTROPY, 0u, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"proc_run", EFF_PROCESS, F_FB, 4u, {M_R, M_R, M_I, M_I}, &TY_INT,
     {&TY_BYTES, &TY_LIST_BYTES, &TY_BYTEBUF, &TY_BYTEBUF}, NULL, 0, 0},
    {"proc_mock_register", EFF_PROCESS, 0u, 4u, {M_R, M_R, M_R, M_R}, &TY_UNIT,
     {&TY_BYTES, &TY_INT, &TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"signal_listen", EFF_SIGNAL, F_FALL, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"signal_poll", EFF_SIGNAL, 0u, 0u, {0}, &TY_INT, {NULL}, NULL, 0, 0},
    {"signal_wait", EFF_SIGNAL, F_FB, 1u, {M_R}, &TY_INT, {&TY_INT}, NULL, 0, 0},
    {"signal_mock_raise", EFF_SIGNAL, 0u, 1u, {M_R}, &TY_UNIT, {&TY_INT}, NULL, 0, 0},
    {"sim_dns_register", 0u, 0u, 2u, {M_R, M_R}, &TY_UNIT, {&TY_BYTES, &TY_BYTES}, NULL, 0, 0},
    {"sim_fault_fired", 0u, 0u, 1u, {M_R}, &TY_BOOL, {&TY_INT}, NULL, 0, 0},
    {"sim_is_active", 0u, 0u, 0u, {0}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"sim_net_partition", 0u, F_BLK, 2u, {M_R, M_R}, &TY_UNIT, {&TY_INT, &TY_INT}, NULL, 0, 0},
    {"sim_net_heal", 0u, F_BLK, 0u, {0}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"sim_yield", 0u, F_BLK, 0u, {0}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"sim_crash_recover", 0u, F_BLK, 0u, {0}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"bytes_slice", 0u, F_POLY, 3u, {M_R, M_R, M_R}, NULL,
     {&TY_BYTES, &TY_INT, &TY_INT}, NULL, 0, 0},
    {"buf_slice", 0u, F_POLY, 3u, {M_R, M_R, M_R}, NULL,
     {&TY_BYTEBUF, &TY_INT, &TY_INT}, NULL, 0, 0},
    {"str_slice", 0u, F_POLY, 1u, {M_R}, NULL, {NULL}, NULL, 0, 0},
    {"expect", 0u, F_POLY, 1u, {M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"expect_eq", 0u, F_POLY, 2u, {M_R, M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"is_ok", 0u, F_POLY, 1u, {M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"unwrap_or", 0u, F_POLY, 2u, {M_T, M_T}, NULL, {NULL}, NULL, 0, 0},
    {"unwrap_err_or", 0u, F_POLY, 2u, {M_T, M_T}, NULL, {NULL}, NULL, 0, 0},
    {"map_err", 0u, F_POLY, 2u, {M_T, M_T}, NULL, {NULL}, NULL, 0, 0},
    {"cown_id", 0u, F_POLY, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 0},
    {"cown_read", 0u, F_POLY, 1u, {M_R}, NULL, {NULL}, NULL, 0, 0},
    {"wire_size", 0u, F_POLY, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 0},
    {"wire_view", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"wire_view_checked", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"wire_decode", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"wire_to_bytes", 0u, F_POLY | F_FALL, 1u, {M_R}, &TY_BYTES, {NULL}, NULL, 0, 0},
    {"wire_append", 0u, F_POLY | F_FALL | F_APP, 2u, {M_I, M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"arena_new", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"arena_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "Arena", 0, 0},
    {"arena_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 65536},
    {"arena_push", 0u, F_POLY, 2u, {M_I, M_T}, NULL, {NULL}, NULL, 0, 0},
    {"arena_get", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"arena_set", 0u, F_POLY | F_FALL, 3u, {M_I, M_R, M_T}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"arena_remove", 0u, F_POLY | F_FALL, 2u, {M_I, M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"handle_id", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 65535},
    {"freeze", 0u, F_POLY, 1u, {M_T}, NULL, {NULL}, NULL, 0, 0},
    {"frozen_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "FrozenArena", 0, 0},
    {"frozen_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 65536},
    {"pool_new", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"pool_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "Pool", 0, 0},
    {"pool_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 65536},
    {"pool_push", 0u, F_POLY, 2u, {M_I, M_T}, NULL, {NULL}, NULL, 0, 0},
    {"pool_get", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"pool_set", 0u, F_POLY | F_FALL, 3u, {M_I, M_R, M_T}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"pool_remove", 0u, F_POLY | F_FALL, 2u, {M_I, M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"pool_handle_id", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 65535},
    {"list_new", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"list_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "List", 0, 0},
    {"list_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 1048576},
    {"list_cap", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 1048576},
    {"list_clear", 0u, F_POLY, 1u, {M_I}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"list_push", 0u, F_POLY | F_FALL | F_APP | F_IV, 2u, {M_I, M_T}, &TY_INT,
     {NULL}, NULL, 0, 1048575},
    {"list_get", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"list_set", 0u, F_POLY | F_FALL, 3u, {M_I, M_R, M_T}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"list_pop", 0u, F_POLY, 1u, {M_I}, NULL, {NULL}, NULL, 0, 0},
    {"list_swap", 0u, F_POLY | F_FALL, 3u, {M_I, M_R, M_R}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"map_new", 0u, F_POLY, 3u, {M_R, M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"map_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "Map", 0, 0},
    {"map_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 1835008},
    {"map_cap", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 2097152},
    {"map_clear", 0u, F_POLY, 1u, {M_I}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"map_put", 0u, F_POLY | F_FALL, 3u, {M_I, M_R, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"map_get", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"map_has", 0u, F_POLY, 2u, {M_R, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"map_remove", 0u, F_POLY, 2u, {M_I, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"map_get_slice", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"map_has_slice", 0u, F_POLY, 2u, {M_R, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"map_get_view", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"map_keys", 0u, F_POLY, 1u, {M_R}, NULL, {NULL}, NULL, 0, 0},
    {"set_new", 0u, F_POLY, 2u, {M_R, M_R}, NULL, {NULL}, NULL, 0, 0},
    {"set_free", 0u, F_POLY, 1u, {M_T}, &TY_UNIT, {NULL}, "Set", 0, 0},
    {"set_len", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 1835008},
    {"set_cap", 0u, F_POLY | F_IV, 1u, {M_R}, &TY_INT, {NULL}, NULL, 0, 2097152},
    {"set_clear", 0u, F_POLY, 1u, {M_I}, &TY_UNIT, {NULL}, NULL, 0, 0},
    {"set_add", 0u, F_POLY | F_FALL, 2u, {M_I, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"set_has", 0u, F_POLY, 2u, {M_R, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"set_has_slice", 0u, F_POLY, 2u, {M_R, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
    {"set_remove", 0u, F_POLY, 2u, {M_I, M_R}, &TY_BOOL, {NULL}, NULL, 0, 0},
};

const BuiltinSpec *builtin_spec_table(size_t *out_count) {
    assert(out_count != NULL);
    *out_count = sizeof(BUILTIN_SPECS) / sizeof(BUILTIN_SPECS[0]);
    return BUILTIN_SPECS;
}

const BuiltinSpec *builtin_spec_find(const char *name) {
    assert(name != NULL);
    size_t count = sizeof(BUILTIN_SPECS) / sizeof(BUILTIN_SPECS[0]);
    for (size_t i = 0u; i < count; i++) {
        if (strcmp(name, BUILTIN_SPECS[i].name) == 0) {
            return &BUILTIN_SPECS[i];
        }
    }
    return NULL;
}

TypeRef *builtin_spec_result(RainArena *arena, const BuiltinSpec *spec) {
    assert(arena != NULL);
    assert(spec != NULL);
    if (spec->ret_type == NULL) { return NULL; }
    if ((spec->flags & BF_FALLIBLE) == 0u) { return spec->ret_type; }
    if (spec->ret_type == &TY_INT) { return &TY_RES_INT; }
    if (spec->ret_type == &TY_UNIT) { return &TY_RES_UNIT; }
    return type_make(arena, "Result", spec->ret_type, &TY_INT);
}

bool builtin_spec_arg_needs_ptr(const BuiltinSpec *spec, uint32_t idx) {
    assert(spec != NULL);
    if (idx >= spec->arity || idx >= 4u) { return false; }
    if (spec->param_modes[idx] == MODE_TAKE) { return false; }
    const TypeRef *ty = spec->arg_types[idx];
    if (ty == NULL) { return false; }
    if (ty == &TY_INT || ty == &TY_FLOAT64 || ty == &TY_BOOL || ty == &TY_ANY_SLICE) {
        return false;
    }
    return true;
}

TypeRef *file_stat_field_type(const char *name) {
    assert(name != NULL);
    if (strcmp(name, "is_dir") == 0) { return &TY_BOOL; }
    if (strcmp(name, "size") == 0 || strcmp(name, "mtime_ms") == 0) { return &TY_INT; }
    return NULL;
}
