#include "jqutil_v2/jqutil.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <net/if.h>
#include <netinet/in.h>
#include <linux/memfd.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace JQUTIL_NS;

extern char **environ;

namespace penmesh_jsapi {

static const char *kRoot = "/tmp/penmesh";
static const char *kSocket = "/tmp/penmesh/penmesh.sock";
static std::atomic<uint32_t> gRequestId(1);
static std::mutex gStartMutex;

static int connectDaemon()
{
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    struct sockaddr_un addr;
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof(addr)); addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", kSocket);
    if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
        close(fd); return -1;
    }
    return fd;
}

static std::string jsonEscape(const std::string &value)
{
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
        unsigned char c = value[i];
        if (c == '\"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c == '\n') out += "\\n";
        else if (c >= 0x20) out += static_cast<char>(c);
    }
    return out;
}

static bool request(const std::string &method, const std::string &params,
                    std::string &result, std::string &error)
{
    int fd = connectDaemon(); char buffer[32768]; ssize_t n;
    uint32_t id = gRequestId.fetch_add(1);
    if (fd < 0) { error = "penmeshd is not running"; return false; }
    std::ostringstream os;
    os << "{\"id\":" << id << ",\"method\":\"" << method
       << "\",\"params\":" << (params.empty() ? "{}" : params) << "}";
    std::string wire = os.str();
    if (send(fd, wire.data(), wire.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(wire.size()) ||
        (n = recv(fd, buffer, sizeof(buffer) - 1, 0)) <= 0) {
        error = "penmeshd IPC failed"; close(fd); return false;
    }
    close(fd); buffer[n] = 0; std::string response(buffer);
    if (response.find("\"ok\":true") == std::string::npos) {
        error = response; return false;
    }
    size_t begin = response.find("\"result\":");
    if (begin == std::string::npos) { error = "invalid penmeshd response"; return false; }
    begin += 9; result = response.substr(begin, response.size() - begin - 1);
    return true;
}

static bool validateAsset(const std::string &path, std::string &error)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_size == 0) {
        error = "missing or empty packaged asset: " + path;
        return false;
    }
    return true;
}

static bool validateAssets(const std::string &assetDir, std::string &error)
{
    static const char *files[] = {
        "penmeshd", "tun.ko", "bes2600-txfix2.ko",
        "firmware/regulatory.db", "firmware/regulatory.db.p7s"
    };
    if (assetDir.empty() || assetDir[0] != '/') {
        error = "penmesh.start requires an absolute packaged asset directory";
        return false;
    }
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        if (!validateAsset(assetDir + "/" + files[i], error)) return false;
    return true;
}

static bool runProgram(const char *path, const std::vector<std::string> &args, std::string &error)
{
    pid_t pid = fork(); int status;
    if (pid < 0) { error = std::string("fork failed: ") + strerror(errno); return false; }
    if (pid == 0) {
        std::vector<char *> argv; argv.push_back(const_cast<char *>(path));
        for (size_t i = 0; i < args.size(); ++i) argv.push_back(const_cast<char *>(args[i].c_str()));
        argv.push_back(NULL); execv(path, argv.data()); _exit(127);
    }
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::ostringstream os; os << path;
        for (size_t i = 0; i < args.size(); ++i) os << " " << args[i];
        os << " failed"; error = os.str(); return false;
    }
    return true;
}

static bool moduleLoaded(const char *name)
{
    std::string path = std::string("/sys/module/") + name;
    return access(path.c_str(), F_OK) == 0;
}

static bool loadPackagedModule(const std::string &path, const char *params,
                               const char *moduleName, std::string &error)
{
    if (moduleLoaded(moduleName)) return true;
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) { error = "open " + path + " failed: " + strerror(errno); return false; }
    int rc = static_cast<int>(syscall(SYS_finit_module, fd, params, 0));
    int saved = errno; close(fd);
    if (rc == 0 || (saved == EEXIST && moduleLoaded(moduleName))) return true;
    std::ostringstream os;
    os << "finit_module " << path << " failed: " << strerror(saved)
       << " (errno " << saved << ")";
    error = os.str(); return false;
}

static bool loadSystemModule(const std::string &path, const std::vector<std::string> &params,
                             const char *moduleName, std::string &error)
{
    if (moduleLoaded(moduleName)) return true;
    std::vector<std::string> args; args.push_back(path);
    args.insert(args.end(), params.begin(), params.end());
    if (runProgram("/sbin/insmod", args, error)) return true;
    /* Some device BusyBox builds report failure after the kernel completed insertion. */
    for (int i = 0; i < 10; ++i) {
        if (moduleLoaded(moduleName)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

static bool legacyFirmwareOverlayMounted()
{
    std::ifstream mounts("/proc/self/mountinfo"); std::string line;
    while (std::getline(mounts, line))
        if (line.find(" /lib/firmware ") != std::string::npos &&
            line.find("penmesh/firmware-root") != std::string::npos) return true;
    return false;
}

static bool cleanupLegacyFirmwareOverlay(std::string &error)
{
    if (!legacyFirmwareOverlayMounted()) return true;
    if (umount2("/lib/firmware", MNT_DETACH) == 0) return true;
    error = std::string("remove legacy firmware overlay failed: ") + strerror(errno);
    return false;
}

static bool commandOutputContains(const char *path, const std::vector<std::string> &args,
                                  const char *needle)
{
    int pipes[2]; if (pipe(pipes) != 0) return false;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pipes[1], STDOUT_FILENO); dup2(pipes[1], STDERR_FILENO);
        close(pipes[0]); close(pipes[1]);
        std::vector<char *> argv; argv.push_back(const_cast<char *>(path));
        for (size_t i = 0; i < args.size(); ++i) argv.push_back(const_cast<char *>(args[i].c_str()));
        argv.push_back(NULL); execv(path, argv.data()); _exit(127);
    }
    close(pipes[1]); std::string output; char buffer[512]; ssize_t n;
    while ((n = read(pipes[0], buffer, sizeof(buffer))) > 0) output.append(buffer, static_cast<size_t>(n));
    close(pipes[0]); int status = 0; if (pid > 0) waitpid(pid, &status, 0);
    return pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
           output.find(needle) != std::string::npos;
}

static bool loadCfg80211WithPackagedRegdb(const std::string &assetDir, std::string &error)
{
    std::string firmwareDir = assetDir + "/firmware";
    if (!cleanupLegacyFirmwareOverlay(error)) return false;
    if (mount(firmwareDir.c_str(), "/lib/firmware", NULL, MS_BIND, NULL) != 0) {
        error = "bind packaged regulatory firmware failed: " + std::string(strerror(errno));
        return false;
    }
    bool ok = loadSystemModule("/system/lib/modules/cfg80211.ko", {"ieee80211_regdom=CN"},
                               "cfg80211", error);
    if (ok) {
        std::string ignored;
        /* The module parameter can activate CN before BusyBox iw accepts a set request. */
        runProgram("/sbin/iw", {"reg", "set", "CN"}, ignored);
        ok = false;
        for (int i = 0; i < 30; ++i) {
            if (commandOutputContains("/sbin/iw", {"reg", "get"}, "country CN:")) { ok = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!ok) error = "cfg80211 did not activate packaged CN regulatory database";
    }
    int unmountResult = umount2("/lib/firmware", MNT_DETACH);
    if (unmountResult != 0 && ok) {
        error = "restore original /lib/firmware failed: " + std::string(strerror(errno));
        ok = false;
    }
    return ok;
}

static bool removeModule(const char *name, std::string &error)
{
    if (!moduleLoaded(name)) return true;
    for (int i = 0; i < 30; ++i) {
        if (runProgram("/sbin/rmmod", {name}, error)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (!moduleLoaded(name)) return true;
    }
    return false;
}

static bool ensureTun(const std::string &assetDir, std::string &error)
{
    if (access("/dev/net/tun", F_OK) == 0) return true;
    if (!loadPackagedModule(assetDir + "/tun.ko", "", "tun", error)) return false;
    for (int i = 0; i < 20; ++i) {
        if (access("/dev/net/tun", F_OK) == 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    error = "tun module loaded but /dev/net/tun was not created";
    return false;
}

static std::string firstPhy()
{
    DIR *dir = opendir("/sys/class/ieee80211");
    if (!dir) return "";
    struct dirent *entry; std::string result;
    while ((entry = readdir(dir)) != NULL) if (!strncmp(entry->d_name, "phy", 3)) {
        result = entry->d_name; break;
    }
    closedir(dir); return result;
}

static bool interfaceIsUp(const char *name)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0); struct ifreq ifr;
    if (fd < 0) return false;
    memset(&ifr, 0, sizeof(ifr)); snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", name);
    bool up = ioctl(fd, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_UP);
    close(fd); return up;
}

static bool configureMonitor(std::string &error)
{
    std::string ignored;
    if (!runProgram("/sbin/ip", {"link", "set", "mon0", "up"}, ignored) && !interfaceIsUp("mon0")) {
        error = ignored; return false;
    }
    for (int i = 0; i < 30; ++i) {
        runProgram("/sbin/iw", {"dev", "mon0", "set", "channel", "149"}, ignored);
        if (commandOutputContains("/sbin/iw", {"dev", "mon0", "info"}, "channel 149")) break;
        if (i == 29) { error = "mon0 did not switch to channel 149"; return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    for (int i = 0; i < 10; ++i) {
        runProgram("/sbin/iw", {"dev", "mon0", "set", "txpower", "fixed", "3000"}, ignored);
        if (commandOutputContains("/sbin/iw", {"dev", "mon0", "info"}, "txpower 30.00 dBm")) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    error = "mon0 did not reach 30 dBm"; return false;
}

static bool prepareRuntime(const std::string &assetDir, std::string &error)
{
    mkdir(kRoot, 0755);
    if (!validateAssets(assetDir, error) || !ensureTun(assetDir, error)) return false;
    if (if_nametoindex("mon0") != 0) return configureMonitor(error);

    if (access("/sys/module/bes2600/parameters/monitor_tx", F_OK) != 0) {
        /* Entering monitor-only mode intentionally releases the managed STA. */
        runProgram("/usr/bin/killall", {"wpa_supplicant"}, error);
        runProgram("/sbin/ip", {"link", "set", "wlan0", "down"}, error);
        if (!removeModule("bes2600", error)) return false;
        if (!removeModule("mac80211", error) ||
            !removeModule("cfg80211", error) ||
            !loadCfg80211WithPackagedRegdb(assetDir, error) ||
            !loadSystemModule("/system/lib/modules/mac80211.ko", {}, "mac80211", error) ||
            !loadPackagedModule(assetDir + "/bes2600-txfix2.ko", "monitor_tx=1", "bes2600", error))
            return false;
    }
    std::string phy;
    for (int i = 0; i < 60 && phy.empty(); ++i) {
        phy = firstPhy();
        if (phy.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (phy.empty()) { error = "no Wi-Fi phy after loading bes2600"; return false; }
    runProgram("/usr/bin/killall", {"wpa_supplicant"}, error);
    runProgram("/sbin/iw", {"dev", "wlan0", "del"}, error);
    runProgram("/sbin/iw", {"reg", "set", "CN"}, error);
    if (!runProgram("/sbin/iw", {"phy", phy, "interface", "add", "mon0", "type", "monitor", "flags", "active"}, error) &&
        if_nametoindex("mon0") == 0) return false;
    return configureMonitor(error);
}

static int packagedDaemonMemfd(const std::string &path, std::string &error)
{
    int source = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (source < 0) { error = "open " + path + " failed: " + strerror(errno); return -1; }
    /* Keep the descriptor open across execveat; it also makes memfd origin observable in /proc. */
    int target = static_cast<int>(syscall(SYS_memfd_create, "penmeshd", 0));
    if (target < 0) { error = std::string("memfd_create penmeshd failed: ") + strerror(errno); close(source); return -1; }
    char buffer[16384]; ssize_t n;
    while ((n = read(source, buffer, sizeof(buffer))) > 0) {
        char *p = buffer; ssize_t left = n;
        while (left > 0) {
            ssize_t written = write(target, p, static_cast<size_t>(left));
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) { error = std::string("write penmeshd memfd failed: ") + strerror(errno); close(source); close(target); return -1; }
            p += written; left -= written;
        }
    }
    int saved = errno; close(source);
    if (n < 0 || lseek(target, 0, SEEK_SET) < 0 || fchmod(target, 0700) != 0) {
        if (n < 0) errno = saved;
        error = std::string("prepare penmeshd memfd failed: ") + strerror(errno);
        close(target); return -1;
    }
    return target;
}

class JSPenMesh : public JQPublishObject {
public:
    JSPenMesh() : listening_(false) {}
    ~JSPenMesh() override { stopListener(); }
    void start(JQAsyncInfo &info);
    void stop(JQAsyncInfo &info);
    void getStatus(JQAsyncInfo &info) { proxy(info, "getStatus", "{}"); }
    void getNeighbors(JQAsyncInfo &info) { proxy(info, "getNeighbors", "{}"); }
    void getTopology(JQAsyncInfo &info) { proxy(info, "getTopology", "{}"); }
    void getRoutes(JQAsyncInfo &info) { proxy(info, "getRoutes", "{}"); }
    void sendMessage(JQAsyncInfo &info);
    void setChannel(JQAsyncInfo &info);
    void runPing(JQAsyncInfo &info);
    void enableTx(JQAsyncInfo &info) { proxy(info, "enableTx", "{}"); }
protected:
    void OnGCCollect() override { stopListener(); JQPublishObject::OnGCCollect(); }
    void onSubscribe(const char *) override { startListener(); }
private:
    void proxy(JQAsyncInfo &info, const std::string &method, const std::string &params);
    void startListener();
    void stopListener();
    void listenerLoop();
    std::atomic<bool> listening_;
    std::thread listener_;
};

void JSPenMesh::proxy(JQAsyncInfo &info, const std::string &method, const std::string &params)
{
    std::string result, error;
    if (!request(method, params, result, error)) { info.postError("%s", error.c_str()); return; }
    info.postJSON(result);
}

void JSPenMesh::start(JQAsyncInfo &info)
{
    std::lock_guard<std::mutex> startLock(gStartMutex);
    std::string result, error;
    if (request("getStatus", "{}", result, error)) {
        startListener(); info.postJSON(result); return;
    }
    std::string assetDir = info.Length() > 0 ? info[0].string_value() : "";
    if (!prepareRuntime(assetDir, error)) {
        info.postError("%s", error.c_str()); return;
    }
    int daemonFd = packagedDaemonMemfd(assetDir + "/penmeshd", error);
    if (daemonFd < 0) { info.postError("%s", error.c_str()); return; }
    std::string launchErrorPath = std::string(kRoot) + "/launch.error";
    unlink(launchErrorPath.c_str());
    pid_t first = fork();
    if (first < 0) { close(daemonFd); info.postError("fork failed: %s", strerror(errno)); return; }
    if (first == 0) {
        pid_t second;
        if (setsid() < 0) _exit(126);
        second = fork(); if (second < 0) _exit(126); if (second > 0) _exit(0);
        int nullfd = open("/dev/null", O_RDWR);
        int logfd = open((std::string(kRoot) + "/daemon.log").c_str(),
                         O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (nullfd >= 0) { dup2(nullfd, 0); if (nullfd > 2) close(nullfd); }
        if (logfd >= 0) { dup2(logfd, 1); dup2(logfd, 2); if (logfd > 2) close(logfd); }
        char *argv[] = {const_cast<char *>("penmeshd"), const_cast<char *>("--interface"),
                       const_cast<char *>("mon0"), const_cast<char *>("--tun"),
                       const_cast<char *>("penmesh0"), const_cast<char *>("--state-dir"),
                       const_cast<char *>(kRoot), const_cast<char *>("--tx-disabled"), NULL};
        syscall(SYS_execveat, daemonFd, "", argv, ::environ, AT_EMPTY_PATH);
        int saved = errno;
        int errorFd = open(launchErrorPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (errorFd >= 0) {
            dprintf(errorFd, "execveat memfd failed: %s (errno %d)\n", strerror(saved), saved);
            close(errorFd);
        }
        _exit(127);
    }
    waitpid(first, NULL, 0);
    close(daemonFd);
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (request("getStatus", "{}", result, error)) {
            startListener(); info.postJSON(result); return;
        }
    }
    std::ifstream launchError(launchErrorPath.c_str()); std::string launchDetail;
    std::getline(launchError, launchDetail);
    if (!launchDetail.empty()) info.postError("%s", launchDetail.c_str());
    else info.postError("penmeshd did not become ready; verify mon0 and /dev/net/tun");
}

void JSPenMesh::stop(JQAsyncInfo &info)
{
    proxy(info, "stop", "{}"); stopListener();
}

void JSPenMesh::sendMessage(JQAsyncInfo &info)
{
    if (info.Length() < 2) { info.postError("sendMessage(destination, text) requires two arguments"); return; }
    uint32_t destination = static_cast<uint32_t>(info[0].int_value()); std::string message = info[1].string_value();
    std::ostringstream params;
    params << "{\"destination\":" << destination << ",\"text\":\"" << jsonEscape(message) << "\"}";
    proxy(info, "sendMessage", params.str());
}

void JSPenMesh::setChannel(JQAsyncInfo &info)
{
    if (info.Length() < 1) { info.postError("channel is required"); return; }
    unsigned channel = static_cast<unsigned>(info[0].int_value());
    if (channel != 149 && channel != 153 && channel != 157 && channel != 161 && channel != 165) {
        info.postError("supported channels are 149, 153, 157, 161, and 165"); return;
    }
    pid_t pid = fork(); int status;
    if (pid == 0) {
        char value[8]; snprintf(value, sizeof(value), "%u", channel);
        execl("/sbin/iw", "iw", "dev", "mon0", "set", "channel", value, static_cast<char *>(NULL));
        _exit(127);
    }
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status)) {
        info.postError("failed to set monitor channel"); return;
    }
    Bson::object result; result["channel"] = static_cast<int>(channel); info.post(result);
}

void JSPenMesh::runPing(JQAsyncInfo &info)
{
    if (info.Length() < 1) { info.postError("destination NodeID is required"); return; }
    unsigned destination = static_cast<unsigned>(info[0].int_value());
    if (!destination || destination >= 0xffff) { info.postError("invalid destination NodeID"); return; }
    char ip[32]; snprintf(ip, sizeof(ip), "10.42.%u.%u", destination >> 8, destination & 255);
    int pipes[2]; if (pipe(pipes) != 0) { info.postError("pipe failed"); return; }
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pipes[1], STDOUT_FILENO); dup2(pipes[1], STDERR_FILENO);
        close(pipes[0]); close(pipes[1]);
        execl("/bin/ping", "ping", "-I", "penmesh0", "-c", "4", "-W", "1", ip,
              static_cast<char *>(NULL));
        execl("/sbin/ping", "ping", "-I", "penmesh0", "-c", "4", "-W", "1", ip,
              static_cast<char *>(NULL));
        _exit(127);
    }
    close(pipes[1]); std::string output; char buffer[512]; ssize_t n;
    while ((n = read(pipes[0], buffer, sizeof(buffer))) > 0 && output.size() < 16384)
        output.append(buffer, static_cast<size_t>(n));
    close(pipes[0]); int status = 0; waitpid(pid, &status, 0);
    Bson::object result; result["ok"] = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    result["destination"] = ip; result["output"] = output; info.post(result);
}

void JSPenMesh::startListener()
{
    if (listening_.exchange(true)) return;
    listener_ = std::thread(&JSPenMesh::listenerLoop, this);
}

void JSPenMesh::stopListener()
{
    if (!listening_.exchange(false)) return;
    if (listener_.joinable()) listener_.join();
}

void JSPenMesh::listenerLoop()
{
    while (listening_) {
        int fd = connectDaemon();
        if (fd < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
        struct timeval timeout = {0, 500000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        while (listening_) {
            char buffer[32768]; ssize_t n = recv(fd, buffer, sizeof(buffer) - 1, 0);
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            if (n <= 0) break;
            buffer[n] = 0; std::string event(buffer);
            size_t ep = event.find("\"event\":\"");
            size_t dp = event.find("\"data\":");
            if (ep == std::string::npos || dp == std::string::npos) continue;
            ep += 9; size_t end = event.find('\"', ep); if (end == std::string::npos) continue;
            std::string topic = event.substr(ep, end - ep);
            std::string data = event.substr(dp + 7, event.size() - dp - 8);
            publishJSON(topic, data);
        }
        close(fd);
    }
}

static JSValue createPenMesh(JQModuleEnv *env)
{
    JQFunctionTemplateRef tpl = JQFunctionTemplate::New(env, "penmesh");
    tpl->InstanceTemplate()->setObjectCreator([]() { return new JSPenMesh(); });
    tpl->SetProtoMethodPromise("start", &JSPenMesh::start);
    tpl->SetProtoMethodPromise("stop", &JSPenMesh::stop);
    tpl->SetProtoMethodPromise("getStatus", &JSPenMesh::getStatus);
    tpl->SetProtoMethodPromise("getNeighbors", &JSPenMesh::getNeighbors);
    tpl->SetProtoMethodPromise("getTopology", &JSPenMesh::getTopology);
    tpl->SetProtoMethodPromise("getRoutes", &JSPenMesh::getRoutes);
    tpl->SetProtoMethodPromise("sendMessage", &JSPenMesh::sendMessage);
    tpl->SetProtoMethodPromise("setChannel", &JSPenMesh::setChannel);
    tpl->SetProtoMethodPromise("runPing", &JSPenMesh::runPing);
    tpl->SetProtoMethodPromise("enableTx", &JSPenMesh::enableTx);
    JSPenMesh::InitTpl(tpl);
    return tpl->CallConstructor();
}

void penmesh_init(JQModuleEnv *env) { env->setModuleExport("penmesh", createPenMesh(env)); }

} // namespace penmesh_jsapi
