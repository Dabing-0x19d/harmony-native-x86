#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/ioctl.h>

namespace OHOS {

struct RawSptr {
    void* ptr = nullptr;
};

class Parcel {
public:
    Parcel();
    virtual ~Parcel();
    bool WriteBool(bool v);
    bool WriteInt8(int8_t v);
    bool WriteUint8(uint8_t v);
    bool WriteUint16(uint16_t v);
    bool WriteInt32(int32_t v);
    bool WriteUint32(uint32_t v);
    bool WriteString8WithLength(const char* v, size_t len);
    bool WriteString16WithLength(const char16_t* v, size_t len);
    bool WriteStr(const char* s) { return WriteString8WithLength(s, strlen(s)); }
    bool ReadInt32(int32_t& v);
    int32_t ReadInt32();
    uint32_t ReadUint32();
    uint8_t pad[256];
};

class MessageParcel : public Parcel {
public:
    MessageParcel();
    ~MessageParcel();
    bool WriteToken(const char16_t* name, size_t len) {
        return WriteInt32(0x100) && WriteInt32(0) && WriteString16WithLength(name, len);
    }
    uint8_t mpad[256];
};

class MessageOption {
public:
    MessageOption(int flags = 0, int waitTime = 4);
    int flags_;
    int waitTime_;
};

class SystemAbilityManagerClient {
public:
    static SystemAbilityManagerClient& GetInstance();
};

} // namespace OHOS

using namespace OHOS;

extern "C" void _ZN4OHOS26SystemAbilityManagerClient23GetSystemAbilityManagerEv(RawSptr* out, SystemAbilityManagerClient* self);

using GetSaFn = void (*)(RawSptr* out, void* sam, int32_t saId);
using SendReqFn = int (*)(void* obj, uint32_t code, MessageParcel& data, MessageParcel& reply, MessageOption& opt);

static void* call_get_sa(void* sam, int32_t saId) {
    RawSptr out{nullptr};
    void** vt = *reinterpret_cast<void***>(sam);
    auto fn = reinterpret_cast<GetSaFn>(vt[5]); // ISystemAbilityManager::GetSystemAbility (+0x28)
    fn(&out, sam, saId);
    return out.ptr;
}

static int call_send_req(void* obj, uint32_t code, MessageParcel& data, MessageParcel& reply, MessageOption& opt) {
    void** vt = *reinterpret_cast<void***>(obj);
    auto fn = reinterpret_cast<SendReqFn>(vt[1]); // IRemoteObject::SendRequest (+0x08)
    return fn(obj, code, data, reply, opt);
}

static uint64_t find_netmanager_token() {
    FILE* f = fopen("/data/service/el0/access_token/nativetoken.json", "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(f); return 0; }
    char* buf = static_cast<char*>(malloc(static_cast<size_t>(sz) + 1));
    if (!buf) { fclose(f); return 0; }
    size_t n = fread(buf, 1, static_cast<size_t>(sz), f);
    buf[n] = '\0';
    fclose(f);

    uint64_t tok = 0;
    const char* p = strstr(buf, "\"netmanager\"");
    if (p) {
        const char* t = strstr(p, "\"tokenId\"");
        if (t) {
            const char* colon = strchr(t, ':');
            if (colon) tok = strtoull(colon + 1, nullptr, 10);
        }
    }
    free(buf);
    return tok;
}

static void write_inet_addr(Parcel& p, uint8_t type, uint8_t family, uint8_t prefixlen,
                            const char* addr, const char* mask = "") {
    p.WriteUint8(type);
    p.WriteUint8(family);
    p.WriteUint8(prefixlen);
    p.WriteStr(addr);
    p.WriteStr(mask);
    p.WriteStr("");
    p.WriteUint8(0);
}

static void write_route(Parcel& p, const char* iface, const char* gw) {
    p.WriteStr(iface);
    write_inet_addr(p, 1, 2, 0, "0.0.0.0", "");
    write_inet_addr(p, 1, 2, 0, gw, "");
    p.WriteInt32(1);     // RTN_UNICAST
    p.WriteInt32(1500);  // mtu
    p.WriteBool(false);  // isHost
    p.WriteBool(true);   // hasGateway
    p.WriteBool(true);   // isDefaultRoute
    p.WriteBool(false);  // isExcludedRoute
}

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int) { g_stop = 1; }

int main(int argc, char** argv) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    const char* iface = (argc > 1) ? argv[1] : "eth0";
    const char* ip = (argc > 2) ? argv[2] : "192.168.1.2";
    const char* gw = (argc > 3) ? argv[3] : "192.168.1.1";
    const char* dns_arr[8];
    int dns_cnt = 0;
    for (int i = 4; i < argc && dns_cnt < 8; i++) dns_arr[dns_cnt++] = argv[i];
    if (dns_cnt == 0) {
        dns_arr[dns_cnt++] = "223.5.5.5";
        dns_arr[dns_cnt++] = "114.114.114.114";
        dns_arr[dns_cnt++] = "8.8.8.8";
    }

    // Dynamically resolve netmanager's native access token (grants CONNECTIVITY_INTERNAL)
    uint64_t token = 0;
    for (int tries = 0; tries < 30 && token == 0; tries++) {
        token = find_netmanager_token();
        if (token == 0) usleep(500000);
    }
    if (token != 0) {
        int tfd = open("/dev/access_token_id", O_RDWR);
        if (tfd >= 0) {
            int r = ioctl(tfd, 0x40084102UL, &token);
            fprintf(stderr, "[msh_netd] set token=%llu ret=%d\n", (unsigned long long)token, r);
            close(tfd);
        }
    } else {
        fprintf(stderr, "[msh_netd] WARN: netmanager token not found in nativetoken.json\n");
    }
    setresgid(1099, 1099, 1099);
    setresuid(1099, 1099, 1099);

    auto& samc = SystemAbilityManagerClient::GetInstance();
    RawSptr sam{nullptr};
    _ZN4OHOS26SystemAbilityManagerClient23GetSystemAbilityManagerEv(&sam, &samc);
    if (!sam.ptr) {
        fprintf(stderr, "[msh_netd] GetSystemAbilityManager failed\n");
        return 1;
    }

    void* netConn = nullptr;
    for (int tries = 0; tries < 60 && !netConn; tries++) {
        netConn = call_get_sa(sam.ptr, 1151);
        if (!netConn) usleep(500000);
    }
    if (!netConn) {
        fprintf(stderr, "[msh_netd] NetConnManager SA 1151 not found\n");
        return 2;
    }
    fprintf(stderr, "[msh_netd] Connected to NetConnManager SA 1151\n");

    const char16_t desc[] = u"OHOS.NetManagerStandard.INetConnService";
    constexpr size_t desc_len = (sizeof(desc) / sizeof(char16_t)) - 1;
    MessageOption opt;

    // 1. RegisterNetSupplier (cmd = 6)
    uint32_t supplierId = 0;
    {
        MessageParcel data, reply;
        data.WriteToken(desc, desc_len);
        data.WriteUint32(3); // BEARER_ETHERNET = 3
        data.WriteStr(iface);
        data.WriteUint32(2);
        data.WriteUint32(12); // NET_CAPABILITY_INTERNET
        data.WriteUint32(11); // NET_CAPABILITY_NOT_METERED
        int rc = call_send_req(netConn, 6, data, reply, opt);
        int32_t err = -1;
        reply.ReadInt32(err);
        if (rc == 0 && err == 0) {
            supplierId = reply.ReadUint32();
        }
        fprintf(stderr, "[msh_netd] RegisterNetSupplier rc=%d err=%d supplierId=%u\n", rc, err, supplierId);
        if (rc != 0 || err != 0 || supplierId == 0) return 3;
    }

    // 2. UpdateNetSupplierInfo (cmd = 9) FIRST so supplier becomes available & allocates netId
    {
        MessageParcel data, reply;
        data.WriteToken(desc, desc_len);
        data.WriteUint32(supplierId);
        data.WriteBool(true);     // isAvailable
        data.WriteBool(false);    // isRoaming
        data.WriteInt8(100);      // strength
        data.WriteUint32(0);      // frequency
        data.WriteUint32(1000000);// linkUpBandwidthKbps
        data.WriteUint32(1000000);// linkDownBandwidthKbps
        data.WriteInt32(0);       // uid
        data.WriteStr("");        // ident
        data.WriteInt32(60);      // score

        int rc = call_send_req(netConn, 9, data, reply, opt);
        int32_t err = reply.ReadInt32();
        fprintf(stderr, "[msh_netd] UpdateNetSupplierInfo rc=%d err=%d\n", rc, err);
    }

    // 3. UpdateNetLinkInfo (cmd = 10)
    {
        MessageParcel data, reply;
        data.WriteToken(desc, desc_len);
        data.WriteUint32(supplierId);
        data.WriteStr(iface);
        data.WriteStr("");
        data.WriteUint32(1);
        write_inet_addr(data, 1, 2, 24, ip, "255.255.255.0");
        data.WriteUint32((uint32_t)dns_cnt);
        for (int i = 0; i < dns_cnt; i++) {
            write_inet_addr(data, 1, 2, 0, dns_arr[i], "");
        }
        data.WriteUint32(1);
        write_route(data, iface, gw);
        data.WriteUint16(1500);
        data.WriteStr("");
        data.WriteStr("");
        data.WriteBool(false);
        data.WriteBool(true);
        data.WriteBool(false);
        data.WriteStr("");
        data.WriteUint16(0);
        data.WriteInt32(0);
        data.WriteUint32(0);
        data.WriteStr("");
        data.WriteStr("");

        int rc = call_send_req(netConn, 10, data, reply, opt);
        int32_t err = reply.ReadInt32();
        fprintf(stderr, "[msh_netd] UpdateNetLinkInfo rc=%d err=%d\n", rc, err);
    }

    fprintf(stderr, "[msh_netd] Online! Staying resident as supplier %u (iface=%s ip=%s gw=%s)\n",
            supplierId, iface, ip, gw);
    fflush(stderr);
    while (!g_stop) {
        sleep(60);
    }
    return 0;
}
