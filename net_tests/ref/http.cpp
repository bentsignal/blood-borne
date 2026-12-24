// The original's doors for net_tests/http.blood.
#include "ref.h"
#include "core/libraries/network/http.h"
using namespace Libraries;
namespace Libraries::Ssl2 {
int PS4_SYSV_ABI sceSslInit(size_t);
int PS4_SYSV_ABI sceSslTerm();
}
REF int ref_http_init(int m, int s, u64 n) { return Http::sceHttpInit(m, s, n); }
REF int ref_http_term(int c) { return Http::sceHttpTerm(c); }
REF int ref_http_create_template(int c, const char *a, int v, int p) { return Http::sceHttpCreateTemplate(c, a, v, p); }
REF int ref_http_delete_template(int id) { return Http::sceHttpDeleteTemplate(id); }
REF int ref_http_create_connection(int id, const char *url, u32 keep) { return Http::sceHttpCreateConnectionWithURL(id, url, u8(keep) != 0); }
REF int ref_http_delete_connection(int id) { return Http::sceHttpDeleteConnection(id); }
REF int ref_http_create_request(int id, int method, const char *url, u64 n) { return Http::sceHttpCreateRequestWithURL(id, method, url, n); }
REF int ref_http_delete_request(int id) { return Http::sceHttpDeleteRequest(id); }
REF int ref_http_send(int id, const void *body, u64 n) { return Http::sceHttpSendRequest(id, body, n); }
REF int ref_http_read(int id, void *to, u64 n) { return Http::sceHttpReadData(id, to, n); }
REF int ref_http_status(int id, int *to) { return Http::sceHttpGetStatusCode(id, to); }
REF int ref_http_length(int id, int *result, u64 *n) { return Http::sceHttpGetResponseContentLength(id, result, n); }
REF int ref_http_all_headers(int id, char **to, u64 *n) { return Http::sceHttpGetAllResponseHeaders(id, to, n); }
REF int ref_http_add_header(int id, const char *name, const char *value, int mode) { return Http::sceHttpAddRequestHeader(id, name, value, mode); }
REF int ref_http_set_length(int id, u64 n) { return Http::sceHttpSetRequestContentLength(id, n); }
REF int ref_http_set_nonblock(int id, int on) { return Http::sceHttpSetNonblock(id, on); }
REF int ref_http_set_connect_timeout(int id, u32 us) { return Http::sceHttpSetConnectTimeOut(id, us); }
REF int ref_https_enable(int id, u32 flags) { return Http::sceHttpsEnableOption(id, flags); }
REF int ref_https_disable(int id, u32 flags) { return Http::sceHttpsDisableOption(id, flags); }
REF int ref_http_create_epoll(int c, Http::OrbisHttpEpollHandle *to) { return Http::sceHttpCreateEpoll(c, to); }
REF int ref_http_destroy_epoll(int c, Http::OrbisHttpEpollHandle e) { return Http::sceHttpDestroyEpoll(c, e); }
REF int ref_http_set_epoll(int id, Http::OrbisHttpEpollHandle e, void *arg) { return Http::sceHttpSetEpoll(id, e, arg); }
REF int ref_http_unset_epoll(int id) { return Http::sceHttpUnsetEpoll(id); }
REF int ref_http_wait(Http::OrbisHttpEpollHandle e, Http::OrbisHttpNBEvent *to, int most, int us) { return Http::sceHttpWaitRequest(e, to, most, us); }
REF int ref_http_abort_wait(Http::OrbisHttpEpollHandle e) { return Http::sceHttpAbortWaitRequest(e); }
REF int ref_ssl_init(u64 n) { return Ssl2::sceSslInit(n); }
REF int ref_ssl_term() { return Ssl2::sceSslTerm(); }
