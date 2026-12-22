// Run from the application directory. Only supervise the child we started.
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
static volatile sig_atomic_t stopping;
static void stop(int) { stopping = 1; }

static void sample(pid_t pid)
{
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/statm", pid);
    FILE *file = fopen(path, "r");
    long pages = 0;
    if (!file) return;
    const int fields = fscanf(file, "%*s%ld", &pages);
    fclose(file);
    snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    DIR *dir = opendir(path);
    if (!dir) return;
    int count = 0;
    while (auto *entry = readdir(dir))
        if (entry->d_name[0] != '.') ++count;
    closedir(dir);
    if (fields == 1)
        printf("health pid=%d rss_kb=%ld fds=%d\n", pid, pages * (sysconf(_SC_PAGESIZE) / 1024), count);
}

static void supervise(pid_t child)
{
    auto next = Clock::now() + 5s;
    int status = 0;
    for (;;) {
        const auto result = waitpid(child, &status, WNOHANG);
        if (result == child) break;
        if (result < 0) {
            if (errno == EINTR) continue;
            perror("waitpid");
            stopping = 1;
            return;
        }
        if (stopping) {
            kill(child, SIGTERM);
            for (int i = 0; i < 30; ++i) {
                if (waitpid(child, &status, WNOHANG) == child) return;
                usleep(100000);
            }
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            return;
        }
        if (Clock::now() >= next) {
            sample(child);
            next = Clock::now() + 30s;
        }
        usleep(250000);
    }
    printf("exit pid=%d code=%d signal=%d\n", child,
           WIFEXITED(status) ? WEXITSTATUS(status) : -1,
           WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    signal(SIGTERM, stop);
    signal(SIGINT, stop);
    // Hold this lock only in the parent. exec releases the child's copy.
    const int lock = open("ai_guard.lock", O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) return 1;
    unsigned failures = 0;
    while (!stopping) {
        auto start = Clock::now();
        pid_t child = fork();
        if (child == 0) {
            signal(SIGTERM, SIG_DFL);
            signal(SIGINT, SIG_DFL);
            if (!freopen(argc > 1 ? argv[1] : "app_ai.log", "w", stdout) || dup2(STDOUT_FILENO, STDERR_FILENO) < 0)
                _exit(126);
            execl("./app_ai", "app_ai", static_cast<char *>(nullptr));
            _exit(127);
        }
        if (child < 0) perror("fork");
        else {
            printf("start pid=%d\n", child);
            supervise(child);
        }
        if (stopping) break;
        if (Clock::now() - start >= 60s) failures = 0;
        else ++failures;
        if (failures >= 5) {
            puts("paused after 5 short exits; run start_xiaozhi.sh recover-ai");
            return 2;
        }
        const unsigned delay = failures ? 1u << (failures - 1) : 1;
        printf("retry in %us\n", delay);
        for (unsigned i = 0; !stopping && i < delay * 10; ++i) usleep(100000);
    }
    return 0;
}
