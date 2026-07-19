#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *method = argc > 1 ? argv[1] : "getStatus";
    const char *path = argc > 2 ? argv[2] : "/tmp/penmesh/penmesh.sock";
    struct sockaddr_un addr; char request[256], response[32768]; ssize_t n;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (fd < 0) { perror("socket"); return 1; }
    memset(&addr, 0, sizeof(addr)); addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) { fprintf(stderr, "socket path too long\n"); return 2; }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("connect"); return 1; }
    snprintf(request, sizeof(request), "{\"id\":1,\"method\":\"%s\",\"params\":{}}", method);
    if (send(fd, request, strlen(request), MSG_NOSIGNAL) < 0 ||
        (n = recv(fd, response, sizeof(response) - 1, 0)) < 0) { perror("IPC"); return 1; }
    response[n] = 0; puts(response); close(fd); return 0;
}
