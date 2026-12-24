// Everything online: there is no network, and no account, friends or connection behind it. Only pure computation works.
#include "hle_local.h"
#include <arpa/inet.h>

enum { SOCKET_NET_DOWN = 100, SOCKET_BAD_FAMILY = 97, SOCKET_AF_INET = 2, EAI_FAILED = 4 };   // nn::socket's own values
static _Thread_local int t_socket_error = SOCKET_NET_DOWN;

static int64_t no_socket(void) { t_socket_error = SOCKET_NET_DOWN; return -1; }
static void *no_host(void) { t_socket_error = SOCKET_NET_DOWN; return NULL; }
static int last_error(void) { return t_socket_error; }
static Result no_count(uint32_t *count) { if (count) *count = 0; return RES_FAIL; }
static Result no_token(uint64_t *bytes) { if (bytes) *bytes = 0; return RES_FAIL; }
static Result no_certificate(void *connection, Result *error) { (void)connection; if (error) *error = RES_FAIL; return RES_FAIL; }
static Result no_data(void *connection, char *buffer, int *bytes) { (void)connection; (void)buffer; if (bytes) *bytes = 0; return RES_FAIL; }

// The network is never there
TAKEOVERS(k_network) = {
    ANSWER("_ZN2nn4nifm20SubmitNetworkRequestEv", answer_zero), ANSWER("_ZN2nn4nifm20CancelNetworkRequestEv", answer_zero),
    ANSWER("_ZN2nn4nifm22IsNetworkRequestOnHoldEv", answer_zero), ANSWER("_ZN2nn4nifm18IsNetworkAvailableEv", answer_zero),
    ANSWER("_ZN2nn4nifm19SetLocalNetworkModeEb", answer_zero), ANSWER("_ZN2nn4nifm31HandleNetworkRequestErrorResultEv", answer_failure),
    ANSWER("_ZN2nn4nifm22GetCurrentProxySettingEPNS0_12ProxySettingE", answer_failure),
    ANSWER("_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_", answer_failure), ANSWER("_ZN2nn4nifm26GetCurrentPrimaryIpAddressEP7in_addr", no_count),
};

// Sockets
TAKEOVERS(k_sockets) = {
    ANSWER("_ZN2nn6socket4RecvEiPvmNS0_7MsgFlagE", no_socket), ANSWER("_ZN2nn6socket8RecvFromEiPvmNS0_7MsgFlagEPNS0_8SockAddrEPj", no_socket),
    ANSWER("_ZN2nn6socket4SendEiPKvmNS0_7MsgFlagE", no_socket), ANSWER("nnsocketRecv", no_socket),
    ANSWER("nnsocketSend", no_socket), ANSWER("_ZN2nn6socket8ShutdownEiNS0_14ShutdownMethodE", no_socket),
    ANSWER("_ZN2nn6socket6SocketENS0_6FamilyENS0_4TypeENS0_8ProtocolE", no_socket), ANSWER("_ZN2nn6socket4BindEiPKNS0_8SockAddrEj", no_socket),
    ANSWER("_ZN2nn6socket7ConnectEiPKNS0_8SockAddrEj", no_socket), ANSWER("_ZN2nn6socket6ListenEii", no_socket),
    ANSWER("_ZN2nn6socket6AcceptEiPNS0_8SockAddrEPj", no_socket), ANSWER("_ZN2nn6socket5CloseEi", no_socket),
    ANSWER("_ZN2nn6socket11GetPeerNameEiPNS0_8SockAddrEPj", no_socket), ANSWER("_ZN2nn6socket11GetSockNameEiPNS0_8SockAddrEPj", no_socket),
    ANSWER("_ZN2nn6socket10GetSockOptEiNS0_5LevelENS0_6OptionEPvPj", no_socket),
    ANSWER("_ZN2nn6socket10SetSockOptEiNS0_5LevelENS0_6OptionEPKvj", no_socket), ANSWER("_ZN2nn6socket5FcntlEiNS0_12FcntlCommandEz", no_socket),
    ANSWER("_ZN2nn6socket4PollEPNS0_6PollFdEmi", no_socket), ANSWER("_ZN2nn6socket6SelectEiPNS0_5FdSetES2_S2_PNS0_7TimeValE", no_socket),
    ANSWER("_ZN2nn6socket7EventFdEmNS0_12EventFdFlagsE", no_socket), ANSWER("_ZN2nn6socket11EventFdReadEiPm", no_socket),
    ANSWER("_ZN2nn6socket12EventFdWriteEim", no_socket),
    ANSWER("_ZN2nn6socket17ResolverGetOptionEPNS0_14ResolverOptionENS0_17ResolverOptionKeyE", no_socket),
    ANSWER("_ZN2nn6socket17ResolverSetOptionERKNS0_14ResolverOptionE", no_socket), ANSWER("nnsocketSocket", no_socket),
    ANSWER("nnsocketBind", no_socket), ANSWER("nnsocketConnect", no_socket),
    ANSWER("nnsocketClose", no_socket), ANSWER("nnsocketGetPeerName", no_socket),
    ANSWER("nnsocketGetSockName", no_socket), ANSWER("nnsocketGetSockOpt", no_socket),
    ANSWER("nnsocketSetSockOpt", no_socket), ANSWER("nnsocketFcntl", no_socket),
    ANSWER("nnsocketPoll", no_socket), ANSWER("nnsocketResolverGetOption", no_socket),
    ANSWER("nnsocketResolverSetOption", no_socket), ANSWER("nnsocketGetHostByNameWithOptions", no_host),
    ANSWER("_ZN2nn6socket12FreeAddrInfoEPNS0_8AddrInfoE", answer_zero),
};

// Secure connections
TAKEOVERS(k_ssl) = {
    ANSWER("_ZN2nn3ssl7Context15ImportClientPkiEPmPKcS4_jj", answer_failure),
    ANSWER("_ZN2nn3ssl7Context15ImportServerPkiEPmPKcjNS0_17CertificateFormatE", answer_failure),
    ANSWER("_ZN2nn3ssl7Context9ImportCrlEPmPKcj", answer_failure), ANSWER("_ZN2nn3ssl7Context6CreateENS1_10SslVersionE", answer_failure),
    ANSWER("_ZN2nn3ssl7Context7DestroyEv", answer_failure), ANSWER("_ZN2nn3ssl10Connection6CreateEPNS0_7ContextE", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection7DestroyEv", answer_failure), ANSWER("_ZN2nn3ssl10Connection11DoHandshakeEv", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection11SetHostNameEPKcj", answer_failure), ANSWER("_ZN2nn3ssl10Connection9SetIoModeENS1_6IoModeE", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection19SetSessionCacheModeENS1_16SessionCacheModeE", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection19SetSocketDescriptorEi", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection4PollEPNS1_9PollEventES3_j", answer_failure), ANSWER("nnsslConnectionCreate", answer_failure),
    ANSWER("nnsslConnectionDestroy", answer_failure), ANSWER("nnsslConnectionDoHandshakeWithCertBuffer", answer_failure),
    ANSWER("nnsslConnectionGetConnectionId", answer_failure), ANSWER("nnsslConnectionGetNextAlpnProto", answer_failure),
    ANSWER("nnsslConnectionGetVerifyCertError", answer_failure), ANSWER("nnsslConnectionPeek", answer_failure),
    ANSWER("nnsslConnectionPending", answer_failure), ANSWER("nnsslConnectionRead", answer_failure),
    ANSWER("nnsslConnectionSetHostName", answer_failure), ANSWER("nnsslConnectionSetIoMode", answer_failure),
    ANSWER("nnsslConnectionSetNextAlpnProto", answer_failure), ANSWER("nnsslConnectionSetOption", answer_failure),
    ANSWER("nnsslConnectionSetSessionCacheMode", answer_failure), ANSWER("nnsslConnectionSetSocketDescriptor", answer_failure),
    ANSWER("nnsslConnectionSetVerifyOption", answer_failure), ANSWER("nnsslConnectionWrite", answer_failure),
    ANSWER("nnsslContextDestroy", answer_failure), ANSWER("nnsslContextGetContextId", answer_failure),
    ANSWER("_ZN2nn3ssl10Connection18GetVerifyCertErrorEPNS_6ResultE", no_certificate), ANSWER("_ZN2nn3ssl10Connection4PeekEPcPij", no_data),
};

// Online accounts
TAKEOVERS(k_accounts) = {
    ANSWER("_ZN2nn7account12AsyncContextC1Ev", answer_zero), ANSWER("_ZN2nn7account42NintendoAccountAuthorizationRequestContextD1Ev", answer_zero),
    ANSWER("_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE", answer_failure),
    ANSWER("_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE", answer_failure),
    ANSWER("_ZN2nn7account40ShowLicenseRequirementsForNetworkServiceERKNS0_10UserHandleE", answer_failure),
    ANSWER("_ZN2nn7account44EnsureNetworkServiceAccountIdTokenCacheAsyncEPNS0_12AsyncContextERKNS0_10UserHandleE", answer_failure),
    ANSWER("_ZN2nn7account12AsyncContext9GetResultEv", answer_failure),
    ANSWER("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE", no_token),
};

// Friends, invitations and presence
TAKEOVERS(k_friends) = {
    ANSWER("_ZN2nn7friends12AsyncContextC1Ev", answer_zero), ANSWER("_ZN2nn7friends12AsyncContextD1Ev", answer_zero),
    ANSWER("_ZN2nn7friends17NotificationQueueC1Ev", answer_zero), ANSWER("_ZN2nn7friends17NotificationQueueD1Ev", answer_zero),
    ANSWER("_ZN2nn7friends38TryPopFriendInvitationNotificationInfoEPNS_7account3UidEPmPvm", answer_zero),
    ANSWER("_ZNK2nn7friends12AsyncContext9GetResultEv", answer_failure),
    ANSWER("_ZN2nn7friends14GetProfileListEPNS0_12AsyncContextEPNS0_7ProfileERKNS_7account3UidEPKNS5_23NetworkServiceAccountIdEi", answer_failure),
    ANSWER("_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendERKNS_7account3UidEPKNS3_23NetworkServiceAccountIdEi", answer_failure),
    ANSWER("_ZN2nn7friends14AddPlayHistoryERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameES6_", answer_failure),
    ANSWER("_ZN2nn7friends29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyERKNS_7account3UidEb", answer_failure),
    ANSWER("_ZN2nn7friends17NotificationQueue10InitializeERKNS_7account3UidE", answer_failure),
    ANSWER("_ZN2nn7friends17NotificationQueue3PopEPNS0_16NotificationInfoE", answer_failure),
    ANSWER("_ZN2nn7friends21StartFriendInvitationERKNS_7account3UidEiRKNS0_35FriendInvitationGameModeDescriptionEPKvm", answer_failure),
    ANSWER("_ZN2nn7friends28StartSendingFriendInvitationERKNS_7account3UidEPKNS1_23NetworkServiceAccountIdEiRKNS0_35FriendInvitationGameModeDescriptionEPKvm", answer_failure),
    ANSWER("_ZN2nn7friends18ShowUserDetailInfoERKNS_7account3UidERKNS1_23NetworkServiceAccountIdERKNS0_15InAppScreenNameESA_", answer_failure),
    ANSWER("_ZN2nn7friends12UserPresence10InitializeERKNS_7account3UidE", answer_failure),
    ANSWER("_ZN2nn7friends12UserPresence14SetDescriptionEPKc", answer_failure), ANSWER("_ZN2nn7friends12UserPresence6CommitEv", answer_failure),
    ANSWER("_ZN2nn7friends13GetFriendListEPiPNS0_6FriendEiiRKNS0_12FriendFilterE", no_count),
};

TAKEOVERS(k_socket_errors) = {
    ANSWER("_ZN2nn6socket12GetLastErrorEv", last_error), ANSWER("nnsocketGetLastErrno", last_error),
};
HLE_FORCE("nnsocketSetLastErrno", "the socket error, kept by the host", void, net_set_error, int error) { t_socket_error = error; }
HLE_FORCE("_ZN2nn6socket11GetAddrInfoEPKcS2_PKNS0_8AddrInfoEPPS3_", "name resolution fails", int, net_addr_info, const char *host, const char *service,
          const void *hints, void **result) {
    (void)host; (void)service; (void)hints;
    if (result) *result = NULL;
    return EAI_FAILED;
}
HLE_FORCE("_ZN2nn6socket9InetHtonsEt", "byte order", unsigned, net_htons, unsigned v) { return htons((uint16_t)v); }   // (the caller does not extend v)
HLE_FORCE("_ZN2nn6socket8InetPtonENS0_6FamilyEPKcPv", "text to an IPv4 address", int, net_pton, int family, const char *text, void *address) {
    if (family == SOCKET_AF_INET) return inet_pton(AF_INET, text, address);
    t_socket_error = SOCKET_BAD_FAMILY;
    return -1;
}

// An asynchronous request is over at once, its result a failure
HLE_FORCE("_ZN2nn7account12AsyncContext14GetSystemEventEPNS_2os11SystemEventE", "the request is over", Result, net_account_event, void *request, void *event) {
    (void)request;
    hle_signal_system_event(event);
    return RES_OK;
}
HLE_FORCE("_ZN2nn7friends17NotificationQueue14GetSystemEventEv", "an event that never comes", void *, net_friends_event, void *queue) {
    static guest_event event;
    (void)queue;
    hle_bind_system_event(&event, 0);
    return &event;
}
