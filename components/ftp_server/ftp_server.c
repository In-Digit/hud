/**
 * @file ftp_server.c
 * @brief Минимальный FTP-сервер без аутентификации (анонимный доступ).
 *        Исправлена потокобезопасность: все буферы локальны.
 */

#include "ftp_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "esp_log.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>

static const char *TAG = "FTP";
static TaskHandle_t ftp_task_handle = NULL;
static volatile bool server_stop = false;

/* Контекст сессии – всё локальное */
typedef struct {
    int control_fd;
    char cwd[MAX_PATH_LEN];           // текущий каталог
    struct sockaddr_in data_addr;     // адрес для PORT
    bool port_received;
} ftp_session_ctx_t;

/* Собрать путь: абсолютный аргумент используется как есть,
 * относительный — от текущего каталога. */
static void make_path(const char *cwd, const char *arg,
                      char *out, size_t out_len)
{
    if (arg == NULL || arg[0] == 0) {
        snprintf(out, out_len, "%s", cwd);
    } else if (arg[0] == '/') {
        snprintf(out, out_len, "%s", arg);          /* уже абсолютный */
    } else {
        snprintf(out, out_len, "%s/%s", cwd, arg);
    }
}

static void send_response(int fd, const char *msg) {
    int len = strlen(msg);
    send(fd, msg, len, 0);
    // логгирование обрезаем до 256 символов для читаемости
    char log_msg[256];
    strncpy(log_msg, msg, sizeof(log_msg)-1);
    log_msg[sizeof(log_msg)-1] = '\0';
    size_t l = strlen(log_msg);
    while (l > 0 && (log_msg[l-1] == '\r' || log_msg[l-1] == '\n')) {
        log_msg[--l] = '\0';
    }
    ESP_LOGI(TAG, "RESP: %s", log_msg);
}

static void send_mlsd_entry(int fd, const char *name, const struct stat *st) {
    char line[512];
    char timestr[32];
    strftime(timestr, sizeof(timestr), "%Y%m%d%H%M%S", gmtime(&st->st_mtime));
    snprintf(line, sizeof(line),
             "type=%s;size=%ld;modify=%s; %s\r\n",
             S_ISDIR(st->st_mode) ? "dir" : "file",
             (long)st->st_size,
             timestr,
             name);
    send(fd, line, strlen(line), 0);
}

static void ftp_session(int control_fd) {
    ftp_session_ctx_t ctx;
    ctx.control_fd = control_fd;
    strcpy(ctx.cwd, "/sdcard");
    ctx.port_received = false;

    send_response(control_fd, "220 Fiona FTP ready\r\n");

    int data_fd = -1;
    int pasv_listen_fd = -1;
    char cmd_buf[DATA_BUF_SIZE];

    while (1) {
        memset(cmd_buf, 0, sizeof(cmd_buf));
        int len = recv(control_fd, cmd_buf, sizeof(cmd_buf)-1, 0);
        if (len <= 0) {
            if (len < 0) ESP_LOGE(TAG, "recv error: %d", errno);
            break;
        }

        // удаляем \r\n
        char *cr = strchr(cmd_buf, '\r');
        if (cr) *cr = 0;
        char *lf = strchr(cmd_buf, '\n');
        if (lf) *lf = 0;
        ESP_LOGI(TAG, "CMD: %s", cmd_buf);

        // ---- Обработка команд ----
        if (strncasecmp(cmd_buf, "USER ", 5) == 0) {
            send_response(control_fd, "331 Password ignored\r\n");
        }
        else if (strncasecmp(cmd_buf, "PASS ", 5) == 0) {
            send_response(control_fd, "230 Logged in\r\n");
        }
        else if (strcasecmp(cmd_buf, "PWD") == 0) {
            char resp[256];
            snprintf(resp, sizeof(resp), "257 \"%s\"\r\n", ctx.cwd);
            send_response(control_fd, resp);
        }
        else if (strncasecmp(cmd_buf, "CWD ", 4) == 0) {
            char target[MAX_PATH_LEN];
            /* Защита: не выпускаем за пределы карты. */
            if (strstr(cmd_buf + 4, "..") != NULL) {
                send_response(control_fd, "550 Bad path\r\n");
                continue;
            }
            make_path(ctx.cwd, cmd_buf + 4, target, sizeof(target));
            struct stat st;
            if (stat(target, &st) == 0 && S_ISDIR(st.st_mode)) {
                strcpy(ctx.cwd, target);
                send_response(control_fd, "250 Directory changed\r\n");
            } else {
                send_response(control_fd, "550 No such directory\r\n");
            }
        }
        else if (strcasecmp(cmd_buf, "CDUP") == 0) {
            if (strcmp(ctx.cwd, "/sdcard") == 0) {
                send_response(control_fd, "250 Directory unchanged\r\n");
            } else {
                char *last_slash = strrchr(ctx.cwd, '/');
                if (last_slash) {
                    *last_slash = '\0';
                    struct stat st;
                    if (stat(ctx.cwd, &st) == 0 && S_ISDIR(st.st_mode)) {
                        send_response(control_fd, "250 Directory changed\r\n");
                    } else {
                        *last_slash = '/';
                        send_response(control_fd, "550 Failed to change directory\r\n");
                    }
                } else {
                    send_response(control_fd, "550 Failed to change directory\r\n");
                }
            }
        }
        else if (strncasecmp(cmd_buf, "TYPE ", 5) == 0) {
            send_response(control_fd, "200 Type set\r\n");
        }
        else if (strcasecmp(cmd_buf, "SYST") == 0) {
            send_response(control_fd, "215 UNIX Type: L8\r\n");
        }
        else if (strncasecmp(cmd_buf, "OPTS UTF8", 9) == 0) {
            send_response(control_fd, "200 OK\r\n");
        }
        else if (strcasecmp(cmd_buf, "FEAT") == 0) {
            send_response(control_fd, "211-Features\r\n PASV\r\n MLSD\r\n211 End\r\n");
        }
        else if (strncasecmp(cmd_buf, "SIZE ", 5) == 0) {
            char filepath[MAX_PATH_LEN];
            make_path(ctx.cwd, cmd_buf + 5, filepath, sizeof(filepath));
            struct stat st;
            if (stat(filepath, &st) == 0 && S_ISREG(st.st_mode)) {
                char resp[64];
                snprintf(resp, sizeof(resp), "213 %ld\r\n", (long)st.st_size);
                send_response(control_fd, resp);
            } else {
                send_response(control_fd, "550 File not found\r\n");
            }
        }
        else if (strncasecmp(cmd_buf, "MDTM ", 5) == 0) {
            char filepath[MAX_PATH_LEN];
            make_path(ctx.cwd, cmd_buf + 5, filepath, sizeof(filepath));
            struct stat st;
            if (stat(filepath, &st) == 0) {
                char timestr[32];
                strftime(timestr, sizeof(timestr), "%Y%m%d%H%M%S", gmtime(&st.st_mtime));
                char resp[64];
                snprintf(resp, sizeof(resp), "213 %s\r\n", timestr);
                send_response(control_fd, resp);
            } else {
                send_response(control_fd, "550 File not found\r\n");
            }
        }
        else if (strncasecmp(cmd_buf, "PORT ", 5) == 0) {
            int h1, h2, h3, h4, p1, p2;
            if (sscanf(cmd_buf, "PORT %d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) == 6) {
                ctx.data_addr.sin_family = AF_INET;
                ctx.data_addr.sin_addr.s_addr = htonl((h1 << 24) | (h2 << 16) | (h3 << 8) | h4);
                ctx.data_addr.sin_port = htons((p1 << 8) | p2);
                ctx.port_received = true;
                send_response(control_fd, "200 PORT command successful\r\n");
            } else {
                send_response(control_fd, "501 Syntax error in parameters\r\n");
            }
        }
        else if (strcasecmp(cmd_buf, "PASV") == 0) {
            ctx.port_received = false;
            if (pasv_listen_fd >= 0) close(pasv_listen_fd);
            pasv_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
            if (pasv_listen_fd < 0) {
                send_response(control_fd, "425 Can't open passive connection\r\n");
                continue;
            }
            struct sockaddr_in data_addr;
            data_addr.sin_family = AF_INET;
            data_addr.sin_addr.s_addr = htonl(INADDR_ANY);
            data_addr.sin_port = 0;
            if (bind(pasv_listen_fd, (struct sockaddr*)&data_addr, sizeof(data_addr)) < 0) {
                close(pasv_listen_fd);
                pasv_listen_fd = -1;
                send_response(control_fd, "425 Can't bind passive connection\r\n");
                continue;
            }
            if (listen(pasv_listen_fd, 1) < 0) {
                close(pasv_listen_fd);
                pasv_listen_fd = -1;
                send_response(control_fd, "425 Can't listen passive connection\r\n");
                continue;
            }
            socklen_t addr_len = sizeof(data_addr);
            getsockname(pasv_listen_fd, (struct sockaddr*)&data_addr, &addr_len);
            uint16_t port = ntohs(data_addr.sin_port);

            struct sockaddr_in ctrl_addr;
            socklen_t ctrl_len = sizeof(ctrl_addr);
            getsockname(control_fd, (struct sockaddr*)&ctrl_addr, &ctrl_len);
            uint8_t *ip = (uint8_t*)&ctrl_addr.sin_addr.s_addr;
            char resp[128];
            snprintf(resp, sizeof(resp), "227 Entering Passive Mode (%d,%d,%d,%d,%d,%d)\r\n",
                     ip[0], ip[1], ip[2], ip[3], port/256, port%256);
            send_response(control_fd, resp);
        }
        else if (strncasecmp(cmd_buf, "LIST", 4) == 0 || strncasecmp(cmd_buf, "MLSD", 4) == 0) {
            send_response(control_fd, "150 Opening data connection\r\n");
            // Открываем data-соединение
            if (ctx.port_received) {
                data_fd = socket(AF_INET, SOCK_STREAM, 0);
                if (data_fd >= 0) {
                    if (connect(data_fd, (struct sockaddr*)&ctx.data_addr, sizeof(ctx.data_addr)) < 0) {
                        close(data_fd);
                        data_fd = -1;
                    }
                }
                ctx.port_received = false;
            } else if (pasv_listen_fd >= 0) {
                struct sockaddr_in client_addr;
                socklen_t client_len = sizeof(client_addr);
                data_fd = accept(pasv_listen_fd, (struct sockaddr*)&client_addr, &client_len);
                close(pasv_listen_fd);
                pasv_listen_fd = -1;
            }
            if (data_fd >= 0) {
                DIR *dir = opendir(ctx.cwd);
                if (dir) {
                    struct dirent *entry;
                    while ((entry = readdir(dir)) != NULL) {
                        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                            continue;
                        struct stat st;
                        char full_path[MAX_PATH_LEN];
                        snprintf(full_path, sizeof(full_path), "%s/%s", ctx.cwd, entry->d_name);
                        if (stat(full_path, &st) != 0) continue;
                        if (strncasecmp(cmd_buf, "MLSD", 4) == 0) {
                            send_mlsd_entry(data_fd, entry->d_name, &st);
                        } else {
                            char type = S_ISDIR(st.st_mode) ? 'd' : '-';
                            char line[256];
                            snprintf(line, sizeof(line), "%c %s\r\n", type, entry->d_name);
                            send(data_fd, line, strlen(line), 0);
                        }
                    }
                    closedir(dir);
                }
                close(data_fd);
                data_fd = -1;
                send_response(control_fd, "226 Transfer complete\r\n");
            } else {
                send_response(control_fd, "425 Can't open data connection\r\n");
            }
        }
        else if (strncasecmp(cmd_buf, "RETR ", 5) == 0) {
            char filepath[MAX_PATH_LEN];
            if (strstr(cmd_buf + 5, "..") != NULL) {
                send_response(control_fd, "550 Bad path\r\n");
                continue;
            }
            make_path(ctx.cwd, cmd_buf + 5, filepath, sizeof(filepath));
            FILE *f = fopen(filepath, "rb");
            if (f) {
                send_response(control_fd, "150 Opening data connection\r\n");
                if (ctx.port_received) {
                    data_fd = socket(AF_INET, SOCK_STREAM, 0);
                    if (data_fd >= 0) {
                        if (connect(data_fd, (struct sockaddr*)&ctx.data_addr, sizeof(ctx.data_addr)) < 0) {
                            close(data_fd);
                            data_fd = -1;
                        }
                    }
                    ctx.port_received = false;
                } else if (pasv_listen_fd >= 0) {
                    struct sockaddr_in client_addr;
                    socklen_t client_len = sizeof(client_addr);
                    data_fd = accept(pasv_listen_fd, (struct sockaddr*)&client_addr, &client_len);
                    close(pasv_listen_fd);
                    pasv_listen_fd = -1;
                }
                if (data_fd >= 0) {
                    char fbuf[512];
                    size_t n;
                    while ((n = fread(fbuf, 1, sizeof(fbuf), f)) > 0) {
                        send(data_fd, fbuf, n, 0);
                    }
                    close(data_fd);
                    data_fd = -1;
                    fclose(f);
                    send_response(control_fd, "226 Transfer complete\r\n");
                } else {
                    fclose(f);
                    send_response(control_fd, "425 Can't open data connection\r\n");
                }
            } else {
                send_response(control_fd, "550 File not found\r\n");
            }
        }
        else if (strncasecmp(cmd_buf, "STOR ", 5) == 0) {
            char filepath[MAX_PATH_LEN];
            make_path(ctx.cwd, cmd_buf + 5, filepath, sizeof(filepath));
            FILE *f = fopen(filepath, "wb");
            if (f) {
                send_response(control_fd, "150 Opening data connection\r\n");
                if (ctx.port_received) {
                    data_fd = socket(AF_INET, SOCK_STREAM, 0);
                    if (data_fd >= 0) {
                        if (connect(data_fd, (struct sockaddr*)&ctx.data_addr, sizeof(ctx.data_addr)) < 0) {
                            close(data_fd);
                            data_fd = -1;
                        }
                    }
                    ctx.port_received = false;
                } else if (pasv_listen_fd >= 0) {
                    struct sockaddr_in client_addr;
                    socklen_t client_len = sizeof(client_addr);
                    data_fd = accept(pasv_listen_fd, (struct sockaddr*)&client_addr, &client_len);
                    close(pasv_listen_fd);
                    pasv_listen_fd = -1;
                }
                if (data_fd >= 0) {
                    char fbuf[512];
                    int n;
                    while ((n = recv(data_fd, fbuf, sizeof(fbuf), 0)) > 0) {
                        fwrite(fbuf, 1, n, f);
                    }
                    close(data_fd);
                    data_fd = -1;
                    fclose(f);
                    send_response(control_fd, "226 Transfer complete\r\n");
                } else {
                    fclose(f);
                    send_response(control_fd, "425 Can't open data connection\r\n");
                }
            } else {
                send_response(control_fd, "550 Cannot create file\r\n");
            }
        }
        else if (strncasecmp(cmd_buf, "MKD ", 4) == 0) {
            /* ВАЖНО: путь через make_path, как в RETR/STOR/CWD.
             * Клиент шлёт АБСОЛЮТНЫЙ путь (/sdcard/IMAGES) — раньше он
             * склеивался с cwd и получалось /sdcard//sdcard/IMAGES,
             * mkdir падал, каталог не создавался, и последующий STOR
             * отвечал "550 Cannot create file". */
            char new_path[MAX_PATH_LEN];
            if (strstr(cmd_buf + 4, "..") != NULL) {
                send_response(control_fd, "550 Bad path\r\n");
                continue;
            }
            make_path(ctx.cwd, cmd_buf + 4, new_path, sizeof(new_path));

            if (mkdir(new_path, 0755) == 0) {
                char resp[MAX_PATH_LEN + 32];
                snprintf(resp, sizeof(resp), "257 \"%s\" created\r\n", new_path);
                send_response(control_fd, resp);
            } else {
                send_response(control_fd, "550 Failed to create directory\r\n");
            }
        }
        else if (strcasecmp(cmd_buf, "QUIT") == 0) {
            send_response(control_fd, "221 Bye\r\n");
            break;
        }
        else {
            ESP_LOGW(TAG, "Unknown command: %s", cmd_buf);
            send_response(control_fd, "500 Unknown command\r\n");
        }
    }

    if (pasv_listen_fd >= 0) close(pasv_listen_fd);
    if (data_fd >= 0) close(data_fd);
    shutdown(control_fd, SHUT_RDWR);
    close(control_fd);
    ESP_LOGI(TAG, "Session ended");
}

static void ftp_server_task(void *arg) {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        ESP_LOGE(TAG, "Failed to create socket");
        vTaskDelete(NULL);
        return;
    }

    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(FTP_PORT);
    if (bind(listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "Bind failed, errno=%d", errno);
        close(listen_fd);
        vTaskDelete(NULL);
        return;
    }
    if (listen(listen_fd, 1) < 0) {
        ESP_LOGE(TAG, "Listen failed, errno=%d", errno);
        close(listen_fd);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "FTP server started on port %d", FTP_PORT);

    while (!server_stop) {
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(listen_fd, &readfds);
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int ret = select(listen_fd + 1, &readfds, NULL, NULL, &tv);
        if (ret > 0 && FD_ISSET(listen_fd, &readfds)) {
            struct sockaddr_in client_addr;
            socklen_t client_len = sizeof(client_addr);
            int client_fd = accept(listen_fd, (struct sockaddr*)&client_addr, &client_len);
            if (client_fd >= 0) {
                ESP_LOGI(TAG, "Client connected");
                ftp_session(client_fd);
                ESP_LOGI(TAG, "Client disconnected");
            }
        }
        // проверка сигнала остановки
        uint32_t notif;
        if (xTaskNotifyWait(0, 0, &notif, 0) == pdTRUE) {
            server_stop = true;
        }
    }

    close(listen_fd);
    ftp_task_handle = NULL;
    ESP_LOGI(TAG, "FTP server stopped");
    vTaskDelete(NULL);
}

void ftp_server_start(void) {
    ftp_server_stop();
    server_stop = false;
    xTaskCreatePinnedToCore(ftp_server_task, "ftp", 8192, NULL, 1, &ftp_task_handle, 1);
}

void ftp_server_stop(void) {
    if (ftp_task_handle) {
        xTaskNotifyGive(ftp_task_handle);
        int count = 0;
        while (ftp_task_handle && count < 30) {
            vTaskDelay(pdMS_TO_TICKS(100));
            count++;
        }
        if (ftp_task_handle) {
            ESP_LOGW(TAG, "FTP task did not stop, forced kill");
            vTaskDelete(ftp_task_handle);
            ftp_task_handle = NULL;
        }
    }
}