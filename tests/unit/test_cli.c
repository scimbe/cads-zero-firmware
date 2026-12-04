/* cads_cli: the shared command table's registration hook - an app adds a
 * command once and every transport dispatches it, without the built-ins or
 * each other being shadowed. Output is captured through the session's own
 * write callback, the same seam both real transports use. */

#include <stddef.h>
#include <string.h>

#include "unity.h"

#include "cads/cli/cli.h"

static char s_output[1024];
static size_t s_output_length;
static const char* s_last_args;
static char s_last_args_copy[64];
static unsigned s_calls;

static void capture_write(void* context, const char* text, size_t length) {
    (void)context;
    if(s_output_length + length >= sizeof(s_output)) length = sizeof(s_output) - 1u - s_output_length;
    memcpy(s_output + s_output_length, text, length);
    s_output_length += length;
    s_output[s_output_length] = '\0';
}

static void record_handler(cads_cli_session_t* session, const char* args) {
    s_calls++;
    s_last_args = args;
    strncpy(s_last_args_copy, args, sizeof(s_last_args_copy) - 1u);
    cads_cli_write(session, "ran\r\n");
}

static const cads_cli_command_t s_lab = {"lab", record_handler, "lab test command"};

static cads_cli_session_t s_session;

void setUp(void) {
    s_output_length = 0u;
    s_output[0] = '\0';
    s_last_args = NULL;
    s_last_args_copy[0] = '\0';
    s_calls = 0u;
    cads_cli_session_init(&s_session, capture_write, NULL);
}

void tearDown(void) {
}

static void feed(const char* text) {
    while(*text) cads_cli_session_feed(&s_session, (uint8_t)*text++);
}

/* Runs first: nothing registered yet, so `lab` is an unknown command. */
static void test_unregistered_command_is_unknown(void) {
    feed("lab info\r");
    TEST_ASSERT_EQUAL_UINT(0u, s_calls);
    TEST_ASSERT_NOT_NULL(strstr(s_output, "? unknown command: lab"));
}

static void test_registered_command_dispatches_with_args(void) {
    TEST_ASSERT_TRUE(cads_cli_register(&s_lab));
    feed("  lab   01 trace 5\r");
    TEST_ASSERT_EQUAL_UINT(1u, s_calls);
    TEST_ASSERT_EQUAL_STRING("01 trace 5", s_last_args_copy);
    TEST_ASSERT_NOT_NULL(strstr(s_output, "ran\r\n> "));
}

static void test_registered_command_without_args_gets_empty_string(void) {
    feed("lab\r");
    TEST_ASSERT_EQUAL_UINT(1u, s_calls);
    TEST_ASSERT_NOT_NULL(s_last_args);
    TEST_ASSERT_EQUAL_STRING("", s_last_args_copy);
}

static void test_prefix_does_not_match(void) {
    feed("la\r");
    feed("labx\r");
    TEST_ASSERT_EQUAL_UINT(0u, s_calls);
}

static void test_registering_same_pointer_twice_is_idempotent(void) {
    TEST_ASSERT_TRUE(cads_cli_register(&s_lab));
    feed("help\r");
    /* Listed once, after the built-ins. */
    const char* first = strstr(s_output, "lab - lab test command");
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NULL(strstr(first + 1, "lab - lab test command"));
    TEST_ASSERT_NOT_NULL(strstr(s_output, "echo - "));
}

static void test_name_clash_is_refused(void) {
    static const cads_cli_command_t other_lab = {"lab", record_handler, "second lab"};
    static const cads_cli_command_t fake_help = {"help", record_handler, "shadow"};
    TEST_ASSERT_FALSE(cads_cli_register(&other_lab));
    TEST_ASSERT_FALSE(cads_cli_register(&fake_help));

    /* The built-in still answers, not the would-be shadow. */
    feed("help\r");
    TEST_ASSERT_EQUAL_UINT(0u, s_calls);
}

static void test_invalid_entries_are_refused(void) {
    static const cads_cli_command_t no_name = {NULL, record_handler, ""};
    static const cads_cli_command_t empty_name = {"", record_handler, ""};
    static const cads_cli_command_t no_handler = {"x", NULL, ""};
    TEST_ASSERT_FALSE(cads_cli_register(NULL));
    TEST_ASSERT_FALSE(cads_cli_register(&no_name));
    TEST_ASSERT_FALSE(cads_cli_register(&empty_name));
    TEST_ASSERT_FALSE(cads_cli_register(&no_handler));
}

static void test_table_is_bounded(void) {
    static const cads_cli_command_t extra[] = {
        {"x1", record_handler, ""}, {"x2", record_handler, ""},
        {"x3", record_handler, ""}, {"x4", record_handler, ""},
    };
    /* `lab` already holds one of the CADS_CLI_REGISTERED_MAX slots. */
    size_t accepted = 0u;
    for(size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        if(cads_cli_register(&extra[i])) accepted++;
    }
    TEST_ASSERT_EQUAL_size_t(CADS_CLI_REGISTERED_MAX - 1u, accepted);
    feed("x3\r");
    TEST_ASSERT_EQUAL_UINT(1u, s_calls);
}

static void test_execute_dispatches_without_prompt(void) {
    cads_cli_execute(&s_session, "lab info");
    TEST_ASSERT_EQUAL_UINT(1u, s_calls);
    TEST_ASSERT_EQUAL_STRING("info", s_last_args_copy);
    TEST_ASSERT_EQUAL_STRING("ran\r\n", s_output);
}

static size_t count(const char* haystack, const char* needle) {
    size_t n = 0u;
    for(const char* at = strstr(haystack, needle); at; at = strstr(at + 1, needle)) n++;
    return n;
}

/* PuTTY / Windows telnet / board_cmd.py send CR LF, RFC 854 NVT sends CR
 * NUL, nc on macOS sends LF: each must give exactly one prompt per line. */
static void test_crlf_is_one_line_end(void) {
    feed("echo a\r\n");
    TEST_ASSERT_EQUAL_size_t(1u, count(s_output, "> "));
    s_output_length = 0u;
    s_output[0] = '\0';
    cads_cli_session_feed(&s_session, 'x');
    cads_cli_session_feed(&s_session, '\r');
    cads_cli_session_feed(&s_session, '\0');
    TEST_ASSERT_EQUAL_size_t(1u, count(s_output, "> "));
    TEST_ASSERT_NOT_NULL(strstr(s_output, "? unknown command: x"));
}

static void test_lone_lf_and_blank_lines_still_prompt(void) {
    feed("echo b\n");
    TEST_ASSERT_EQUAL_size_t(1u, count(s_output, "> "));
    feed("\r\n\r\n"); /* two blank lines: two prompts */
    TEST_ASSERT_EQUAL_size_t(3u, count(s_output, "> "));
    feed("\n\n");       /* LF LF is two lines too */
    TEST_ASSERT_EQUAL_size_t(5u, count(s_output, "> "));
}

/* Longer than one CADS_CLI_LINE_MAX * 4 (384 B) piece: must arrive whole. */
static void test_long_write_is_not_truncated(void) {
    static char text[1000];
    for(size_t i = 0; i < sizeof(text) - 1u; i++) text[i] = (char)('a' + (i % 26u));
    text[sizeof(text) - 1u] = '\0';
    cads_cli_write(&s_session, text);
    TEST_ASSERT_EQUAL_size_t(sizeof(text) - 1u, s_output_length);
    TEST_ASSERT_EQUAL_MEMORY(text, s_output, sizeof(text) - 1u);
}

static unsigned s_flushes;
static size_t s_output_at_flush;

static void count_flush(void* context) {
    (void)context;
    s_flushes++;
    s_output_at_flush = s_output_length;
}

/* A buffering transport gets exactly one flush per completed line - after
 * the prompt, so reply and prompt leave together - and none per write. */
static void test_flush_once_per_line_after_prompt(void) {
    s_session.flush = count_flush;
    s_flushes = 0u;
    feed("help\r\n");
    TEST_ASSERT_EQUAL_UINT(1u, s_flushes);
    TEST_ASSERT_EQUAL_size_t(s_output_length, s_output_at_flush);
    TEST_ASSERT_EQUAL_STRING("> ", s_output + s_output_length - 2u);

    cads_cli_flush(&s_session);
    TEST_ASSERT_EQUAL_UINT(2u, s_flushes);
    s_session.flush = NULL;
    cads_cli_flush(&s_session); /* no transport hook: harmless */
}

static void test_builtins_still_work(void) {
    feed("echo hallo\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "hallo\r\n"));
}

/* The board does not echo, the terminal does: a Backspace there only erased
 * on screen while the byte stayed in the line ("lab infx", Backspace, "o"
 * looked like `lab info` and came back unknown). */
static void test_backspace_and_del_edit_the_line(void) {
    feed("echo halx\x7fo\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "halo\r\n"));
    feed("echo hal\x08\x08\x08tschu\x08\x08\x08\x08\x08tschuess\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "tschuess\r\n"));
    TEST_ASSERT_NULL(strstr(s_output, "unknown"));
}

static void test_backspace_on_empty_line_is_harmless(void) {
    feed("\x7f\x7f\x08" "echo a\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "a\r\n"));
    TEST_ASSERT_NULL(strstr(s_output, "unknown"));
}

/* Arrow keys: ESC [ A (normal) and ESC O A (application cursor mode). */
static void test_arrow_keys_are_dropped(void) {
    feed("\x1b[Aecho b\x1b[D\x1b[C\x1b[1;5C\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "b\r\n"));
    feed("\x1bOAecho c\x1bOB\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "c\r\n"));
    TEST_ASSERT_NULL(strstr(s_output, "unknown"));
}

static void test_lone_escape_does_not_swallow_enter(void) {
    feed("echo f\x1b\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "f\r\n"));
    TEST_ASSERT_EQUAL_size_t(1u, count(s_output, "> "));
}

static void test_other_control_bytes_are_dropped(void) {
    feed("echo g\x07\x01\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "g\r\n"));
}

static void test_ctrl_u_discards_the_line(void) {
    feed("foo bar\x15" "echo d\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "d\r\n"));
    TEST_ASSERT_NULL(strstr(s_output, "unknown"));
}

static void test_ctrl_c_discards_the_line_with_fresh_prompt(void) {
    feed("lab ne\x03");
    TEST_ASSERT_EQUAL_UINT(0u, s_calls);
    TEST_ASSERT_NOT_NULL(strstr(s_output, "^C\r\n> "));
    feed("lab info\r");
    TEST_ASSERT_EQUAL_UINT(1u, s_calls);
    TEST_ASSERT_EQUAL_STRING("info", s_last_args_copy);
}

/* UTF-8 is text, not a control byte. */
static void test_utf8_is_kept(void) {
    feed("echo gr\xc3\xbc\xc3\x9f\r");
    TEST_ASSERT_NOT_NULL(strstr(s_output, "gr\xc3\xbc\xc3\x9f\r\n"));
}

/* The helper on its own, as the explorer prompt uses it. */
static void test_line_edit_helper(void) {
    char line[8] = "abc";
    size_t length = 3u;
    uint8_t escape = 0u;
    TEST_ASSERT_FALSE(cads_cli_line_edit(&escape, line, &length, 'x'));
    TEST_ASSERT_FALSE(cads_cli_line_edit(&escape, line, &length, '\r'));
    TEST_ASSERT_TRUE(cads_cli_line_edit(&escape, line, &length, 0x7fu));
    TEST_ASSERT_EQUAL_size_t(2u, length);
    TEST_ASSERT_TRUE(cads_cli_line_edit(&escape, line, &length, 0x1bu));
    TEST_ASSERT_TRUE(cads_cli_line_edit(&escape, line, &length, '['));
    TEST_ASSERT_TRUE(cads_cli_line_edit(&escape, line, &length, 'A'));
    TEST_ASSERT_EQUAL_UINT8(0u, escape);
    TEST_ASSERT_FALSE(cads_cli_line_edit(&escape, line, &length, 'y'));
    TEST_ASSERT_EQUAL_size_t(2u, length);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_unregistered_command_is_unknown);
    RUN_TEST(test_registered_command_dispatches_with_args);
    RUN_TEST(test_registered_command_without_args_gets_empty_string);
    RUN_TEST(test_prefix_does_not_match);
    RUN_TEST(test_registering_same_pointer_twice_is_idempotent);
    RUN_TEST(test_name_clash_is_refused);
    RUN_TEST(test_invalid_entries_are_refused);
    RUN_TEST(test_table_is_bounded);
    RUN_TEST(test_execute_dispatches_without_prompt);
    RUN_TEST(test_builtins_still_work);
    RUN_TEST(test_long_write_is_not_truncated);
    RUN_TEST(test_flush_once_per_line_after_prompt);
    RUN_TEST(test_crlf_is_one_line_end);
    RUN_TEST(test_lone_lf_and_blank_lines_still_prompt);
    RUN_TEST(test_backspace_and_del_edit_the_line);
    RUN_TEST(test_backspace_on_empty_line_is_harmless);
    RUN_TEST(test_arrow_keys_are_dropped);
    RUN_TEST(test_lone_escape_does_not_swallow_enter);
    RUN_TEST(test_other_control_bytes_are_dropped);
    RUN_TEST(test_ctrl_u_discards_the_line);
    RUN_TEST(test_ctrl_c_discards_the_line_with_fresh_prompt);
    RUN_TEST(test_utf8_is_kept);
    RUN_TEST(test_line_edit_helper);
    return UNITY_END();
}
