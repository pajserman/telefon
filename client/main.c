#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "phone.h"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;

static void interrupted(int signal_number)
{
    (void)signal_number;
    stopping = 1;
}

static void event_received(enum phone_event event, int code, const char *detail)
{
    static const char *const labels[] = {
        "registration ready", "registration unavailable", "call incoming", "call ringing",
        "call connected", "call ended", "media active", "error"
    };
    fprintf(event == PHONE_ERROR ? stderr : stdout, "%s code=%d %s\n", labels[event], code, detail);
}

static int read_password(const char *path, char *password, size_t capacity)
{
    FILE *input;
    struct termios original;
    if (path != NULL) {
        int descriptor = open(path, O_RDONLY | O_NOFOLLOW);
        if (descriptor < 0) {
            perror("open password file");
            return -1;
        }
        struct stat info;
        if (fstat(descriptor, &info) != 0 || !S_ISREG(info.st_mode) ||
            info.st_uid != geteuid() || (info.st_mode & 077) != 0) {
            fputs("Password file must be a regular file owned by you with mode 600 or 400.\n", stderr);
            close(descriptor);
            return -1;
        }
        input = fdopen(descriptor, "r");
        if (input == NULL) {
            perror("read password file");
            close(descriptor);
            return -1;
        }
    } else {
        input = fopen("/dev/tty", "r+");
        if (input == NULL) {
            perror("open terminal (use --password-file for headless operation)");
            return -1;
        }
        if (tcgetattr(fileno(input), &original) != 0) {
            perror("read terminal settings");
            fclose(input);
            return -1;
        }
        struct termios hidden = original;
        hidden.c_lflag &= (tcflag_t)~ECHO;
        if (tcsetattr(fileno(input), TCSAFLUSH, &hidden) != 0) {
            perror("disable terminal echo");
            fclose(input);
            return -1;
        }
        fputs("Password: ", input);
        fflush(input);
    }
    char *result = fgets(password, (int)capacity, input);
    int extra = result != NULL && strchr(password, '\n') == NULL ? fgetc(input) : EOF;
    if (path == NULL) {
        if (tcsetattr(fileno(input), TCSAFLUSH, &original) != 0) {
            perror("restore terminal settings");
            fclose(input);
            return -1;
        }
        fputc('\n', input);
    }
    fclose(input);
    if (result == NULL || extra != EOF) {
        fputs("Cannot read password or password exceeds 255 characters.\n", stderr);
        return -1;
    }
    password[strcspn(password, "\r\n")] = '\0';
    if (password[0] == '\0') {
        fputs("Password must not be empty.\n", stderr);
        return -1;
    }
    return 0;
}

static bool valid_server(const char *server)
{
    size_t length = strlen(server);
    if (length == 0 || length > 253)
        return false;
    for (size_t i = 0; i < length; ++i) {
        char c = server[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '.'))
            return false;
    }
    return true;
}

static void usage(const char *name)
{
    fprintf(stderr,
        "Usage: %s --server HOST --number NNNN [--password-file FILE]\n"
        "       [--null-audio [--tone HZ] [--record FILE.wav]]\n"
        "Commands: list, dial NNNN, answer, decline, hangup, quit\n", name);
}

int main(int argc, char **argv)
{
    struct phone_options options = {.on_event = event_received};
    const char *password_file = NULL;
    const struct option arguments[] = {
        {"server", required_argument, NULL, 's'},
        {"number", required_argument, NULL, 'n'},
        {"password-file", required_argument, NULL, 'p'},
        {"null-audio", no_argument, NULL, 'a'},
        {"tone", required_argument, NULL, 't'},
        {"record", required_argument, NULL, 'r'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    int argument;
    while ((argument = getopt_long(argc, argv, "", arguments, NULL)) != -1) {
        switch (argument) {
        case 's': options.server = optarg; break;
        case 'n': options.number = optarg; break;
        case 'p': password_file = optarg; break;
        case 'a': options.null_audio = true; break;
        case 'r': options.record_file = optarg; break;
        case 't': {
            char *end;
            errno = 0;
            unsigned long frequency = strtoul(optarg, &end, 10);
            if (errno != 0 || *end != '\0' || frequency < 100 || frequency > 3000) {
                fputs("Tone frequency must be an integer between 100 and 3000 Hz.\n", stderr);
                return 2;
            }
            options.tone_hz = (unsigned)frequency;
            break;
        }
        case 'h': usage(argv[0]); return 0;
        default: usage(argv[0]); return 2;
        }
    }
    if (options.server == NULL || options.number == NULL ||
        !valid_server(options.server) || optind != argc ||
        (!options.null_audio && (options.tone_hz != 0 || options.record_file != NULL))) {
        usage(argv[0]);
        return 2;
    }
    struct sigaction action = {0};
    action.sa_handler = interrupted;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) != 0 || sigaction(SIGTERM, &action, NULL) != 0) {
        perror("install signal handlers");
        return 1;
    }
    setvbuf(stdin, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    umask(S_IRWXG | S_IRWXO);
    char password[256] = {0};
    if (read_password(password_file, password, sizeof(password)) != 0)
        return 1;
    options.password = password;
    if (phone_start(&options) != 0) {
        phone_stop();
        return 1;
    }
    puts("Commands: list, dial NNNN, answer, decline, hangup, quit");
    int exit_code = 0;
    while (!stopping) {
        if (phone_poll(20) != 0) {
            exit_code = 1;
            break;
        }
        struct pollfd input = {.fd = STDIN_FILENO, .events = POLLIN};
        int available = poll(&input, 1, 0);
        if (available < 0) {
            if (errno == EINTR)
                continue;
            perror("poll input");
            exit_code = 1;
            break;
        }
        if (available == 0)
            continue;
        if (!(input.revents & (POLLIN | POLLHUP))) {
            fputs("Input stream failed.\n", stderr);
            exit_code = 1;
            break;
        }
        char command[128];
        if (fgets(command, sizeof(command), stdin) == NULL) {
            if (ferror(stdin) && !stopping) {
                perror("read command");
                exit_code = 1;
            }
            break;
        }
        if (strchr(command, '\n') == NULL) {
            fputs("Command is too long or missing a newline.\n", stderr);
            int c;
            while ((c = getchar()) != '\n' && c != EOF) {}
            continue;
        }
        command[strcspn(command, "\r\n")] = '\0';
        if (strcmp(command, "quit") == 0)
            break;
        if (strncmp(command, "dial ", 5) == 0)
            phone_dial(command + 5);
        else if (strcmp(command, "answer") == 0)
            phone_answer();
        else if (strcmp(command, "decline") == 0)
            phone_decline();
        else if (strcmp(command, "hangup") == 0)
            phone_hangup();
        else if (strcmp(command, "list") == 0)
            phone_list();
        else
            fputs("Unknown command. Use list, dial NNNN, answer, decline, hangup, or quit.\n", stderr);
    }
    phone_stop();
    volatile char *secret = password;
    for (size_t i = 0; i < sizeof(password); ++i)
        secret[i] = 0;
    return exit_code;
}
