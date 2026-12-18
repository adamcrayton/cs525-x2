#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <ctype.h>
#include <getopt.h>
#include <netdb.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char *host;
    char *port;
} Target;

typedef struct {
    double *connect_ms;
    double *handshake_ms;
    size_t connect_count;
    size_t handshake_count;
    STACK_OF(X509) *chain;
    long openssl_result;
} TargetResults;

static int
usage(const char *program, const char *reason)
{
    if (reason != NULL)
        fprintf(stderr, "%s: %s\n", program, reason);
    fprintf(stderr, "usage: %s [-4 | -6] [-n trials] host[:port] ...\n",
            program);
    return 1;
}

static bool
parse_target(const char *arg, Target *target, char *error, size_t error_size)
{
    const char *host_start = arg;
    const char *host_end = NULL;
    const char *port_start = NULL;
    char port_buffer[6];
    size_t host_len;

    if (arg[0] == '[') {
        struct in6_addr ipv6;
        host_start = arg + 1;
        host_end = strchr(host_start, ']');
        if (host_end == NULL || host_end == host_start) {
            snprintf(error, error_size, "malformed target '%s'", arg);
            return false;
        }
        {
            char *bracket_host = strndup(host_start,
                                         (size_t)(host_end - host_start));
            bool valid_ipv6 = bracket_host != NULL
                && inet_pton(AF_INET6, bracket_host, &ipv6) == 1;
            free(bracket_host);
            if (!valid_ipv6) {
                snprintf(error, error_size,
                         "brackets require an IPv6 literal in target '%s'", arg);
                return false;
            }
        }
        if (host_end[1] == ':') {
            port_start = host_end + 2;
        } else if (host_end[1] != '\0') {
            snprintf(error, error_size, "malformed target '%s'", arg);
            return false;
        }
    } else {
        const char *first_colon = strchr(arg, ':');
        const char *last_colon = strrchr(arg, ':');
        if (first_colon != NULL && first_colon == last_colon) {
            host_end = first_colon;
            port_start = first_colon + 1;
        } else {
            host_end = arg + strlen(arg);
        }
    }

    if (host_end == NULL)
        host_end = host_start + strlen(host_start);
    host_len = (size_t)(host_end - host_start);
    if (host_len == 0) {
        snprintf(error, error_size, "target host must not be empty");
        return false;
    }
    if (port_start != NULL) {
        char *end = NULL;
        unsigned long port;
        if (*port_start == '\0') {
            snprintf(error, error_size, "target port must not be empty");
            return false;
        }
        {
            const char *digit;
            for (digit = port_start; *digit != '\0'; digit++) {
                if (*digit < '0' || *digit > '9') {
                    snprintf(error, error_size,
                             "invalid port in target '%s'", arg);
                    return false;
                }
            }
        }
        errno = 0;
        port = strtoul(port_start, &end, 10);
        if (errno != 0 || *end != '\0' || port == 0 || port > 65535) {
            snprintf(error, error_size, "invalid port in target '%s'", arg);
            return false;
        }
        snprintf(port_buffer, sizeof(port_buffer), "%lu", port);
    }

    target->host = strndup(host_start, host_len);
    target->port = strdup(port_start != NULL ? port_buffer : "443");
    if (target->host == NULL || target->port == NULL) {
        free(target->host);
        free(target->port);
        snprintf(error, error_size, "out of memory");
        return false;
    }
    return true;
}

static double
elapsed_ms(const struct timespec *start, const struct timespec *end)
{
    return (double)(end->tv_sec - start->tv_sec) * 1000.0
         + (double)(end->tv_nsec - start->tv_nsec) / 1000000.0;
}

static bool
time_now(struct timespec *ts)
{
    return clock_gettime(CLOCK_MONOTONIC, ts) == 0;
}

static char *
address_text(const struct sockaddr *address, socklen_t address_len)
{
    char buffer[128];
    if (getnameinfo(address, address_len, buffer, sizeof(buffer), NULL, 0,
                    NI_NUMERICHOST) != 0)
        return NULL;
    return strdup(buffer);
}

static unsigned short
address_port(const struct sockaddr *address)
{
    if (address->sa_family == AF_INET)
        return ntohs(((const struct sockaddr_in *)address)->sin_port);
    if (address->sa_family == AF_INET6)
        return ntohs(((const struct sockaddr_in6 *)address)->sin6_port);
    return 0;
}

static void
format_endpoint(char *buffer, size_t buffer_size, const char *address,
                unsigned short port, int family)
{
    if (family == AF_INET6)
        snprintf(buffer, buffer_size, "[%s]:%u", address, port);
    else
        snprintf(buffer, buffer_size, "%s:%u", address, port);
}

static bool
is_ip_address(const char *host)
{
    struct in_addr ipv4;
    struct in6_addr ipv6;
    return inet_pton(AF_INET, host, &ipv4) == 1
        || inet_pton(AF_INET6, host, &ipv6) == 1;
}

static const char *
address_family_name(int family)
{
    if (family == AF_INET)
        return "IPv4";
    if (family == AF_INET6)
        return "IPv6";
    return "unknown";
}

static char *
name_string(X509_NAME *name)
{
    BIO *bio = BIO_new(BIO_s_mem());
    char *result = NULL;
    BUF_MEM *memory = NULL;
    if (bio == NULL)
        return NULL;
    if (X509_NAME_print_ex(bio, name, 0, XN_FLAG_RFC2253) >= 0
            && BIO_get_mem_ptr(bio, &memory) > 0) {
        result = strndup(memory->data, memory->length);
    }
    BIO_free(bio);
    return result;
}

static STACK_OF(X509) *
copy_peer_chain(SSL *ssl)
{
    STACK_OF(X509) *peer = SSL_get_peer_cert_chain(ssl);
    X509 *leaf = SSL_get1_peer_certificate(ssl);
    STACK_OF(X509) *copy = sk_X509_new_null();
    int i;
    bool has_leaf = false;

    if (copy == NULL || leaf == NULL) {
        sk_X509_free(copy);
        X509_free(leaf);
        return NULL;
    }
    if (peer != NULL) {
        for (i = 0; i < sk_X509_num(peer); i++) {
            X509 *cert = sk_X509_value(peer, i);
            X509 *duplicate = X509_dup(cert);
            if (X509_cmp(cert, leaf) == 0)
                has_leaf = true;
            if (duplicate == NULL || !sk_X509_push(copy, duplicate)) {
                X509_free(duplicate);
                X509_free(leaf);
                sk_X509_pop_free(copy, X509_free);
                return NULL;
            }
        }
    }
    if (!has_leaf) {
        if (!sk_X509_insert(copy, leaf, 0)) {
            X509_free(leaf);
            sk_X509_pop_free(copy, X509_free);
            return NULL;
        }
    } else {
        X509_free(leaf);
    }
    return copy;
}

static bool
dns_name_matches(const char *host, const unsigned char *pattern, size_t length)
{
    size_t host_len = strlen(host);
    size_t i;
    if (length == 0 || memchr(pattern, '\0', length) != NULL)
        return false;
    if (length >= 2 && pattern[0] == '*' && pattern[1] == '.') {
        const char *dot = strchr(host, '.');
        if (dot == NULL || dot == host
                || host_len - (size_t)(dot + 1 - host) != length - 2
                || strncasecmp(dot + 1, (const char *)pattern + 2,
                               length - 2) != 0)
            return false;
        return true;
    }
    if (memchr(pattern, '*', length) != NULL)
        return false;
    if (host_len != length)
        return false;
    for (i = 0; i < length; i++) {
        if ((unsigned char)tolower(pattern[i]) !=
                (unsigned char)tolower((unsigned char)host[i]))
            return false;
    }
    return true;
}

static bool
check_names(const char *host, X509 *leaf, char **matched_name,
            char **printed_names)
{
    GENERAL_NAMES *names = X509_get_ext_d2i(leaf, NID_subject_alt_name,
                                            NULL, NULL);
    BIO *list = BIO_new(BIO_s_mem());
    bool found = false;
    int i;
    BUF_MEM *memory = NULL;

    *matched_name = NULL;
    *printed_names = NULL;
    if (names == NULL || list == NULL) {
        GENERAL_NAMES_free(names);
        BIO_free(list);
        *printed_names = strdup("(no DNS subject alternative names)");
        return false;
    }
    for (i = 0; i < sk_GENERAL_NAME_num(names); i++) {
        GENERAL_NAME *entry = sk_GENERAL_NAME_value(names, i);
        if (entry->type == GEN_DNS) {
            const unsigned char *value =
                ASN1_STRING_get0_data(entry->d.dNSName);
            int value_len = ASN1_STRING_length(entry->d.dNSName);
            if (value_len <= 0 || memchr(value, '\0', (size_t)value_len) != NULL)
                continue;
            if (BIO_ctrl_pending(list) != 0)
                BIO_puts(list, ", ");
            BIO_write(list, value, value_len);
            if (!found && dns_name_matches(host, value, (size_t)value_len)) {
                *matched_name = strndup((const char *)value,
                                        (size_t)value_len);
                found = *matched_name != NULL;
            }
        }
    }
    if (BIO_get_mem_ptr(list, &memory) > 0)
        *printed_names = strndup(memory->data, memory->length);
    if (*printed_names == NULL)
        *printed_names = strdup("(no DNS subject alternative names)");
    GENERAL_NAMES_free(names);
    BIO_free(list);
    return found;
}

static bool
check_dates(STACK_OF(X509) *chain, char *reason, size_t reason_size,
            long *total_days, long *remaining_days)
{
    time_t now = time(NULL);
    ASN1_TIME *now_asn1 = ASN1_TIME_set(NULL, now);
    size_t i;
    bool valid = true;
    long total = 0;
    long remaining = 0;
    if (now_asn1 == NULL) {
        snprintf(reason, reason_size, "could not read current time");
        return false;
    }
    for (i = 0; i < (size_t)sk_X509_num(chain); i++) {
        X509 *cert = sk_X509_value(chain, (int)i);
        int days = 0;
        int seconds = 0;
        int left_days = 0;
        int left_seconds = 0;
        int not_before = ASN1_TIME_compare(X509_get0_notBefore(cert), now_asn1);
        int not_after = ASN1_TIME_compare(X509_get0_notAfter(cert), now_asn1);
        if (i == 0 && ASN1_TIME_diff(&days, &seconds,
                                     X509_get0_notBefore(cert),
                                     X509_get0_notAfter(cert)) == 1)
            total = days;
        if (i == 0 && ASN1_TIME_diff(&left_days, &left_seconds, now_asn1,
                                     X509_get0_notAfter(cert)) == 1)
            remaining = left_days;
        if (not_before == -2 || not_after == -2) {
            snprintf(reason, reason_size, "chain %zu has an invalid date", i);
            valid = false;
            break;
        }
        if (not_before > 0) {
            snprintf(reason, reason_size, "chain %zu is not yet valid", i);
            valid = false;
            break;
        }
        if (not_after < 0) {
            if (ASN1_TIME_diff(&left_days, &left_seconds,
                               X509_get0_notAfter(cert), now_asn1) == 1) {
                snprintf(reason, reason_size, "chain %zu expired %ld days ago",
                         i, (long)left_days);
            } else {
                snprintf(reason, reason_size, "chain %zu has expired", i);
            }
            valid = false;
            break;
        }
    }
    ASN1_TIME_free(now_asn1);
    *total_days = total;
    *remaining_days = remaining;
    return valid;
}

static bool
check_links(STACK_OF(X509) *chain, char *reason, size_t reason_size)
{
    int count = sk_X509_num(chain);
    int i;
    if (count < 1) {
        snprintf(reason, reason_size, "server sent no certificates");
        return false;
    }
    for (i = 0; i + 1 < count; i++) {
        X509 *child = sk_X509_value(chain, i);
        X509 *issuer = sk_X509_value(chain, i + 1);
        EVP_PKEY *key;
        if (X509_NAME_cmp(X509_get_issuer_name(child),
                          X509_get_subject_name(issuer)) != 0) {
            snprintf(reason, reason_size,
                     "chain %d issuer does not match chain %d subject",
                     i, i + 1);
            return false;
        }
        key = X509_get_pubkey(issuer);
        if (key == NULL || X509_verify(child, key) != 1) {
            EVP_PKEY_free(key);
            snprintf(reason, reason_size, "chain %d signature is invalid", i);
            return false;
        }
        EVP_PKEY_free(key);
    }
    snprintf(reason, reason_size, "%d certificates, every signature checks",
             count);
    return true;
}

static bool
check_root(X509_STORE *store, STACK_OF(X509) *chain, char *reason,
           size_t reason_size)
{
    X509_STORE_CTX *context = X509_STORE_CTX_new();
    int i;
    bool found = false;
    if (context == NULL
            || X509_STORE_CTX_init(context, store, sk_X509_value(chain, 0),
                                   chain) != 1) {
        X509_STORE_CTX_free(context);
        snprintf(reason, reason_size, "could not initialize trust-store lookup");
        return false;
    }
    for (i = 0; i < sk_X509_num(chain); i++) {
        X509 *candidate = NULL;
        X509 *cert = sk_X509_value(chain, i);
        if (X509_STORE_CTX_get1_issuer(&candidate, context, cert) == 1) {
            EVP_PKEY *key = X509_get_pubkey(candidate);
            if (key != NULL && X509_verify(cert, key) == 1) {
                char *issuer_name = name_string(X509_get_subject_name(candidate));
                snprintf(reason, reason_size, "chain %d is signed by %s",
                         i, issuer_name != NULL ? issuer_name : "(unknown)");
                free(issuer_name);
                EVP_PKEY_free(key);
                X509_free(candidate);
                found = true;
                break;
            }
            EVP_PKEY_free(key);
            X509_free(candidate);
        }
    }
    X509_STORE_CTX_free(context);
    if (!found)
        snprintf(reason, reason_size, "no chain certificate has a trusted issuer");
    return found;
}

static void
print_certificate(STACK_OF(X509) *chain, const char *host, X509_STORE *store,
                  long openssl_result, bool *passed)
{
    char *matched = NULL;
    char *names = NULL;
    char reason[512];
    long total_days = 0;
    long remaining_days = 0;
    bool dates_ok;
    bool name_ok;
    bool links_ok;
    bool root_ok;
    size_t i;
    char *openssl_message = NULL;

    name_ok = check_names(host, sk_X509_value(chain, 0), &matched, &names);
    dates_ok = check_dates(chain, reason, sizeof(reason), &total_days,
                           &remaining_days);
    printf("  names     %s\n", names != NULL ? names : "(unavailable)");
    printf("  valid     %ld days, %ld left\n", total_days, remaining_days);
    for (i = 0; i < (size_t)sk_X509_num(chain); i++) {
        X509 *cert = sk_X509_value(chain, (int)i);
        char *subject = name_string(X509_get_subject_name(cert));
        char *issuer = name_string(X509_get_issuer_name(cert));
        printf("  chain %zu   s: %s\n            i: %s\n", i,
               subject != NULL ? subject : "(unavailable)",
               issuer != NULL ? issuer : "(unavailable)");
        free(subject);
        free(issuer);
    }

    if (dates_ok) {
        printf("  dates     ok\n");
    } else {
        printf("  dates     FAIL  %s\n", reason);
        *passed = false;
    }
    if (name_ok)
        printf("  name      ok    %s matches %s\n", host, matched);
    else
        printf("  name      FAIL  %s does not match any DNS subject alternative name\n",
               host);
    if (!name_ok)
        *passed = false;

    links_ok = check_links(chain, reason, sizeof(reason));
    printf("  links     %s  %s\n", links_ok ? "ok" : "FAIL", reason);
    if (!links_ok)
        *passed = false;

    root_ok = check_root(store, chain, reason, sizeof(reason));
    printf("  root      %s  %s\n", root_ok ? "ok" : "FAIL", reason);
    if (!root_ok)
        *passed = false;

    openssl_message = strdup(X509_verify_cert_error_string(openssl_result));
    if (openssl_result == X509_V_OK) {
        printf("  openssl   ok\n");
    } else {
        printf("  openssl   %s\n", openssl_message != NULL
               ? openssl_message : "verification failed");
    }
    free(openssl_message);
    printf("  result    %s\n", *passed ? "PASS" : "FAIL");
    free(matched);
    free(names);
}

static void
print_group(SSL *ssl, char *buffer, size_t buffer_size)
{
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    const char *group_name = NULL;
    int group = SSL_get_negotiated_group(ssl);
    if (group != 0)
        group_name = SSL_group_to_name(ssl, group);
    snprintf(buffer, buffer_size, "%s",
             group_name != NULL ? group_name : "unknown");
#else
    int group = SSL_get_shared_curve(ssl, 0);
    const char *group_name = group != 0 ? OBJ_nid2sn(group) : NULL;
    snprintf(buffer, buffer_size, "%s",
             group_name != NULL ? group_name : "unknown");
#endif
}

static void
record_error(const char *target, const char *operation, const char *detail)
{
    fprintf(stderr, "%s: %s: %s\n", target, operation, detail);
}

static bool
run_trial(SSL_CTX *context, const Target *target, int family, size_t trial,
          TargetResults *results)
{
    struct addrinfo hints;
    struct addrinfo *addresses = NULL;
    struct addrinfo *address;
    struct timespec start, end;
    double dns_ms, connect_ms, handshake_ms;
    char service[6];
    char error[512];
    char *remote = NULL;
    char *local = NULL;
    char endpoint[2][144];
    int fd = -1;
    SSL *ssl = NULL;
    bool ok = false;

    printf("%s  trial %zu\n", target->host, trial);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = family;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    snprintf(service, sizeof(service), "%s", target->port);
    ERR_clear_error();
    if (!time_now(&start)) {
        record_error(target->host, "clock_gettime", strerror(errno));
        goto cleanup;
    }
    {
        int gai_error = getaddrinfo(target->host, service, &hints, &addresses);
        if (!time_now(&end)) {
            record_error(target->host, "clock_gettime", strerror(errno));
            goto cleanup;
        }
        dns_ms = elapsed_ms(&start, &end);
        if (gai_error != 0) {
            fprintf(stderr, "%s: DNS lookup failed: %s\n", target->host,
                    gai_strerror(gai_error));
            goto cleanup;
        }
    }
    address = addresses;
    if (address == NULL) {
        record_error(target->host, "DNS lookup", "no addresses returned");
        goto cleanup;
    }
    remote = address_text(address->ai_addr, (socklen_t)address->ai_addrlen);
    if (remote == NULL) {
        record_error(target->host, "DNS lookup", "could not format address");
        goto cleanup;
    }
    if (address->ai_family == AF_INET6)
        snprintf(endpoint[0], sizeof(endpoint[0]), "[%s]:%s", remote,
                 target->port);
    else
        snprintf(endpoint[0], sizeof(endpoint[0]), "%s:%s", remote,
                 target->port);
    printf("  dns       %7.1f ms  %s -> %s (%s)\n", dns_ms,
           target->host, endpoint[0], address_family_name(address->ai_family));

    fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (fd < 0) {
        record_error(target->host, "socket", strerror(errno));
        goto cleanup;
    }
    if (!time_now(&start)) {
        record_error(target->host, "clock_gettime", strerror(errno));
        goto cleanup;
    }
    if (connect(fd, address->ai_addr, address->ai_addrlen) != 0) {
        record_error(target->host, "connect", strerror(errno));
        goto cleanup;
    }
    if (!time_now(&end)) {
        record_error(target->host, "clock_gettime", strerror(errno));
        goto cleanup;
    }
    connect_ms = elapsed_ms(&start, &end);
    results->connect_ms[results->connect_count++] = connect_ms;

    {
        struct sockaddr_storage local_addr;
        struct sockaddr_storage remote_addr;
        socklen_t local_len = sizeof(local_addr);
        socklen_t remote_len = sizeof(remote_addr);
        if (getsockname(fd, (struct sockaddr *)&local_addr, &local_len) != 0
                || getpeername(fd, (struct sockaddr *)&remote_addr,
                               &remote_len) != 0) {
            record_error(target->host, "socket address", strerror(errno));
            goto cleanup;
        }
        local = address_text((struct sockaddr *)&local_addr, local_len);
        free(remote);
        remote = address_text((struct sockaddr *)&remote_addr, remote_len);
        if (local == NULL || remote == NULL) {
            record_error(target->host, "socket address",
                         "could not format local or remote address");
            goto cleanup;
        }
        format_endpoint(endpoint[0], sizeof(endpoint[0]), local,
                        address_port((struct sockaddr *)&local_addr),
                        local_addr.ss_family);
        format_endpoint(endpoint[1], sizeof(endpoint[1]), remote,
                        address_port((struct sockaddr *)&remote_addr),
                        remote_addr.ss_family);
        printf("  connect   %7.1f ms  %s -> %s\n", connect_ms, endpoint[0],
               endpoint[1]);
    }

    ssl = SSL_new(context);
    if (ssl == NULL || SSL_set_fd(ssl, fd) != 1
            || SSL_set1_host(ssl, target->host) != 1
            || (!is_ip_address(target->host)
                && SSL_set_tlsext_host_name(ssl, target->host) != 1)) {
        record_error(target->host, "TLS setup", "OpenSSL setup failed");
        goto cleanup;
    }
    SSL_set_verify(ssl, SSL_VERIFY_NONE, NULL);
    if (!time_now(&start)) {
        record_error(target->host, "clock_gettime", strerror(errno));
        goto cleanup;
    }
    if (SSL_connect(ssl) != 1) {
        unsigned long ssl_error = ERR_get_error();
        if (ssl_error != 0) {
            ERR_error_string_n(ssl_error, error, sizeof(error));
            record_error(target->host, "TLS handshake", error);
        } else {
            record_error(target->host, "TLS handshake", "connection failed");
        }
        goto cleanup;
    }
    if (!time_now(&end)) {
        record_error(target->host, "clock_gettime", strerror(errno));
        goto cleanup;
    }
    handshake_ms = elapsed_ms(&start, &end);
    {
        char group[128];
        print_group(ssl, group, sizeof(group));
        printf("  handshake %7.1f ms  %s %s %s\n", handshake_ms,
               SSL_get_version(ssl), SSL_get_cipher_name(ssl), group);
    }
    results->handshake_ms[results->handshake_count++] = handshake_ms;
    results->openssl_result = SSL_get_verify_result(ssl);
    {
        STACK_OF(X509) *new_chain = copy_peer_chain(ssl);
        if (new_chain == NULL) {
            record_error(target->host, "certificate", "server sent no certificate");
            goto cleanup;
        }
        sk_X509_pop_free(results->chain, X509_free);
        results->chain = new_chain;
    }
    ok = true;

cleanup:
    SSL_free(ssl);
    if (fd >= 0)
        close(fd);
    freeaddrinfo(addresses);
    free(remote);
    free(local);
    return ok;
}

static int
compare_double(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}

static bool
print_statistics(const char *host, TargetResults *results)
{
    double *connect_copy;
    double *handshake_copy;
    size_t connect_count = results->connect_count;
    size_t handshake_count = results->handshake_count;
    size_t connect_middle = connect_count / 2;
    size_t handshake_middle = handshake_count / 2;
    double connect_median;
    double handshake_median;

    if (connect_count == 0 && handshake_count == 0)
        return true;
    connect_copy = connect_count > 0
        ? malloc(connect_count * sizeof(*connect_copy)) : NULL;
    handshake_copy = handshake_count > 0
        ? malloc(handshake_count * sizeof(*handshake_copy)) : NULL;
    if ((connect_count > 0 && connect_copy == NULL)
            || (handshake_count > 0 && handshake_copy == NULL)) {
        fprintf(stderr, "%s: could not calculate timing statistics\n", host);
        free(connect_copy);
        free(handshake_copy);
        return false;
    }
    if (connect_count > 0) {
        memcpy(connect_copy, results->connect_ms,
               connect_count * sizeof(*connect_copy));
        qsort(connect_copy, connect_count, sizeof(*connect_copy),
              compare_double);
        connect_median = connect_count % 2 == 0
            ? (connect_copy[connect_middle - 1] + connect_copy[connect_middle])
                / 2.0
            : connect_copy[connect_middle];
    }
    if (handshake_count > 0) {
        memcpy(handshake_copy, results->handshake_ms,
               handshake_count * sizeof(*handshake_copy));
        qsort(handshake_copy, handshake_count, sizeof(*handshake_copy),
              compare_double);
        handshake_median = handshake_count % 2 == 0
            ? (handshake_copy[handshake_middle - 1]
                + handshake_copy[handshake_middle]) / 2.0
            : handshake_copy[handshake_middle];
    }
    printf("%s  ", host);
    if (connect_count > 0)
        printf("connect min %.1f ms, median %.1f ms", connect_copy[0],
               connect_median);
    else
        printf("connect n/a");
    printf("; ");
    if (handshake_count > 0)
        printf("handshake min %.1f ms, median %.1f ms", handshake_copy[0],
               handshake_median);
    else
        printf("handshake n/a");
    putchar('\n');
    free(connect_copy);
    free(handshake_copy);
    return true;
}

static bool
parse_trial_count(const char *text, size_t *trials)
{
    const char *digit;
    char *end = NULL;
    unsigned long long parsed;
    if (text[0] == '\0')
        return false;
    for (digit = text; *digit != '\0'; digit++) {
        if (*digit < '0' || *digit > '9')
            return false;
    }
    errno = 0;
    parsed = strtoull(text, &end, 10);
    if (errno != 0 || *end != '\0' || parsed == 0
            || parsed > SIZE_MAX / sizeof(double))
        return false;
    *trials = (size_t)parsed;
    return true;
}

int
main(int argc, char **argv)
{
    int family = AF_UNSPEC;
    size_t trials = 1;
    int option;
    SSL_CTX *context = NULL;
    X509_STORE *store;
    int exit_status = 0;
    int target_index;

    while ((option = getopt(argc, argv, "46n:")) != -1) {
        switch (option) {
        case '4':
            if (family == AF_INET6)
                return usage(argv[0], "-4 and -6 are mutually exclusive");
            family = AF_INET;
            break;
        case '6':
            if (family == AF_INET)
                return usage(argv[0], "-4 and -6 are mutually exclusive");
            family = AF_INET6;
            break;
        case 'n':
            if (!parse_trial_count(optarg, &trials))
                return usage(argv[0], "-n requires a positive integer");
            break;
        default:
            return usage(argv[0], "invalid option");
        }
    }
    if (optind == argc)
        return usage(argv[0], "at least one target is required");

    OPENSSL_init_ssl(0, NULL);
    context = SSL_CTX_new(TLS_client_method());
    if (context == NULL) {
        fprintf(stderr, "%s: could not create OpenSSL context\n", argv[0]);
        return 1;
    }
    SSL_CTX_set_verify(context, SSL_VERIFY_NONE, NULL);
    store = SSL_CTX_get_cert_store(context);
    if (SSL_CTX_set_default_verify_paths(context) != 1)
        fprintf(stderr, "%s: warning: could not load default trust store\n",
                argv[0]);

    for (target_index = optind; target_index < argc; target_index++) {
        Target target = { NULL, NULL };
        TargetResults results;
        char target_error[256];
        size_t trial;
        bool target_passed = true;
        bool all_trials_ok = true;

        if (!parse_target(argv[target_index], &target, target_error,
                          sizeof(target_error))) {
            fprintf(stderr, "%s: %s\n", argv[0], target_error);
            exit_status = 1;
            continue;
        }
        memset(&results, 0, sizeof(results));
        if (trials > SIZE_MAX / sizeof(double)
                || (results.connect_ms = calloc(trials, sizeof(double))) == NULL
                || (results.handshake_ms = calloc(trials, sizeof(double))) == NULL) {
            fprintf(stderr, "%s: could not allocate trial results\n", argv[0]);
            free(results.connect_ms);
            free(results.handshake_ms);
            free(target.host);
            free(target.port);
            SSL_CTX_free(context);
            return 1;
        }
        for (trial = 1; trial <= trials; trial++) {
            if (!run_trial(context, &target, family, trial, &results)) {
                all_trials_ok = false;
                exit_status = 1;
            }
        }
        target_passed = all_trials_ok;
        if (results.chain != NULL) {
            print_certificate(results.chain, target.host, store,
                              results.openssl_result, &target_passed);
            if (!target_passed && exit_status == 0)
                exit_status = 2;
        }
        if (results.chain == NULL && all_trials_ok) {
            record_error(target.host, "certificate", "server sent no certificate");
            exit_status = 1;
        }
        if (!print_statistics(target.host, &results))
            exit_status = 1;
        sk_X509_pop_free(results.chain, X509_free);
        free(results.connect_ms);
        free(results.handshake_ms);
        free(target.host);
        free(target.port);
        (void)target_passed;
    }
    SSL_CTX_free(context);
    return exit_status;
}
