// PC側クライアント。MSFSのSimVarを読み、BLEでコントローラーのLCDへ送る。
//

#include <windows.h>
#include <cstdio>
#include <io.h>
#include <share.h>
#include <string>
#include "BLECom.hpp"
#include "RequestSimVar.hpp"

static const ULONGLONG RESEND_INTERVAL_MS = 3000;// 書き込みに失敗したとき、送り直すまでの間隔

static void note(const char* msg) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    printf("[%02d:%02d:%02d] %s\n", t.wHour, t.wMinute, t.wSecond, msg);
}

// コンソールが無いとき(Release)は、出力をexeと同じ名前の .log に書く。動作中も他から読めるように開く
static void redirect_output_if_no_console() {
    if (GetConsoleWindow() != NULL)
        return;
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (n == 0 || n == MAX_PATH)
        return;
    std::wstring log(path, n);
    log = log.substr(0, log.find_last_of(L'.')) + L".log";
    FILE* f;
    FILE* lf = NULL;
    for (int i = 0; (lf = _wfsopen(log.c_str(), L"w", _SH_DENYWR)) == NULL && i < 30; ++i)
        Sleep(100);// 入れ替わった前のものが閉じるまで待つ
    if (lf == NULL || freopen_s(&f, "NUL", "w", stdout) != 0 || _dup2(_fileno(lf), _fileno(stdout)) != 0)
        return;
    setvbuf(stdout, NULL, _IONBF, 0);
}

// 後から起動した方が、前から動いているものを終わらせて入れ替わる(MSFSが落ちて残ったものを片付けるため)
static HANDLE take_over_instance(HANDLE exit_event) {
    HANDLE m = CreateMutexW(NULL, FALSE, L"Local\\FSController_SimConnect");
    if (m == NULL)
        return NULL;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        SetEvent(exit_event);
    const DWORD r = WaitForSingleObject(m, 10000);
    if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) {
        CloseHandle(m);
        return NULL;
    }
    ResetEvent(exit_event);
    return m;
}

int main() {
    HANDLE exit_event = CreateEventW(NULL, TRUE, FALSE, L"Local\\FSController_SimConnect_Exit");
    HANDLE instance = exit_event ? take_over_instance(exit_event) : NULL;
    if (instance == NULL) {
        note("Another instance did not exit");
        return 1;
    }
    redirect_output_if_no_console();// 前のものが終わってから開く(ログを取り合わない)
    auto exit_requested = [&] { return WaitForSingleObject(exit_event, 0) == WAIT_OBJECT_0; };
    note("Start");

    BLECom com;
    for (;;) {
        com.poll();
        const unsigned seen = com.connection_count();
        const ULONGLONG started = GetTickCount64();
        bool resend = false;// 書き込みに失敗した。つながっていれば全部送り直す
        const bool msfs_quit = data_request(
            [&](uint8_t* buf, uint8_t* buf_end) {
                if (!com.write_data(buf, buf_end))
                    resend = true;
            },
            [&] {
                if (exit_requested())
                    return true;
                com.poll();
                if (com.connection_count() != seen)
                    return true;// つながり直した(コントローラーが再起動したかもしれない)
                return resend && com.connected() && GetTickCount64() - started > RESEND_INTERVAL_MS;
            });
        if (msfs_quit || exit_requested())
            break;
        note("Send everything again");
        com.drop_characteristic();
    }
    note("Exit");
    ReleaseMutex(instance);
    CloseHandle(instance);
    CloseHandle(exit_event);
    return 0;
}
