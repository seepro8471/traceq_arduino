// 사장님 12-24 — 서버가 `Ok!`(PC 는 저장하고 "완료" 안내) 뒤 태그에 완료 표시를 못 쓰면 PC 에 한 줄로 알린다: `Not Complete Write 0040`.
//  세척관리가 그 줄로 "다시 대 주세요" 를 말한다. 줄은 접촉 뒤 700ms 조용할 때만 — `Ok!` 와 한 덩이로 붙으면 델파이가 저장을 건너뛴다.
//  완료 표시는 닿고 확인만 끊긴 한 자리는, 다시 대면 거부(Not W and D) 대신 남은 칸을 마저 지우고 완료음.
//  막으면 안 되는 것: 안 씻은 다른 스코프의 거부 · 그 사이 새 환자를 받은 태그의 칸 · 60초 뒤 · 재부팅 뒤 · 새로 발급한 태그.
#include "common.h"

static SimCard a, b;
static uint32_t s_end;      // 접촉 처리(소리 포함)가 끝난 순간
static const char *const kLineA = "\r\nNot Complete Write 0040\r\n";
static const char *const kLineB = "Not Complete Write 0041\r\n";

static void done_scope(SimCard &t, uint8_t uid, int no)              // 세척·소독을 마치고 서버로 온 스코프
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{1, 1, 1, 1, 1, false, 0, 2});
    set_record(t, SECTOR2_WASHING_START, 1, rel_date(9, 0, 0));
    set_record(t, SECTOR3_WASHING_END, 1, rel_date(9, 4, 0));
    set_record(t, SECTOR5_DISINFECTION_START, 2, rel_date(9, 5, 0));
    set_record(t, SECTOR6_DISINFECTION_END, 2, rel_date(9, 23, 0));
    set_record(t, SECTOR1_GATEWAY, 7, rel_date(8, 50, 0));
    memcpy(t.data[SECTOR2_PATIENT_KEY], "OLDKEY", 6);
    memcpy(t.data[SECTOR2_PATIENT_NAME], "OLDNAME", 7);
    memcpy(t.data[SECTOR15_EXAMINATION_SUBJECT], "OLDSUBJ1", 8);
}
static bool nz(const SimCard &c, uint8_t blk) { for (uint8_t i = 0; i < 16; ++i) if (c.data[blk][i]) return true; return false; }
static bool left(const SimCard &c)                                   // 지난 검사·환자 칸이 하나라도 남았나
{
    return nz(c, SECTOR1_GATEWAY) || nz(c, SECTOR2_PATIENT_KEY) || nz(c, SECTOR2_PATIENT_NAME) || nz(c, SECTOR15_EXAMINATION_SUBJECT);
}
static bool committed(const SimCard &c) { const Process p = get_process(c); return p.WashingStatus == 0 && p.DisinfectionCount == 0; }
static uint8_t count(const char *s)
{
    uint8_t n = 0;
    for (const char *p = g_serialOut; (p = strstr(p, s)) != nullptr; ++p) ++n;
    return n;
}
static uint8_t any_line() { return count("Not Complete Write"); }
// 한 번 댔다 뗀다 — cut > 0 이면 카드 동작 cut 번 뒤에 이탈. 로그는 이 접촉부터.
static void contact(SimCard &t, int16_t cut = 0)
{
    logs_clear();
    buzz_clear();
    t.opCount = 0;
    t.removeAfterOps = cut;
    serial_inject("Z", 1);
    card_place(&t);
    run_loops(1);
    s_end = g_ms - 30;
    card_remove();
    t.removeAfterOps = 0;
}
static void until(uint32_t ms) { while (g_ms - s_end < ms) run_loops(1); }   // 접촉 끝에서 ms 가 지날 때까지 loop
static bool failed() { return serial_has("Ok!") && lcd_has("Write Error") && buzz_count(100) == 4 && buzz_count(150) == 0; }
static bool completed() { return buzz_count(150) == 1 && buzz_count(100) == 0 && buzz_count(600) == 0; }
static void settle() { s_end = g_ms; until(300); sim_advance_ms(61000UL); run_loops(2); logs_clear(); }   // 앞 표지를 비운다
static int16_t s_pre, s_torn;                                       // 커밋 전 이탈 · 커밋은 닿고 확인만 끊긴 이탈
static void fail_pre()  { settle(); done_scope(a, 0x31, 40); contact(a, s_pre); }
static void fail_torn() { settle(); done_scope(a, 0x31, 40); contact(a, s_torn); }

int main()
{
    rtc_set(rel_date(10, 0, 0));
    boot('S');
    serial_inject("Z", 1);
    GUARDED(serialEvent());
    run_loops(1);

    // ── S: 이탈 자리 전부 — 줄은 완료 표시를 못 썼을 때(Write Error)만, 정확히 한 번 ──
    {
        uint8_t nOk = 0, nErr = 0, nErrLine = 0, nOtherLine = 0;
        bool whole = false;
        for (int16_t n = 1; n < 120; ++n)
        {
            settle();
            done_scope(a, 0x31, 40);
            contact(a, n);
            const bool cut = a.opCount > (uint16_t)n;
            const bool ok = serial_has("Ok!"), err = failed(), com = committed(a);
            until(2500);
            const uint8_t lines = any_line();
            if (!cut) { whole = completed() && lines == 0 && !left(a); break; }
            if (ok) ++nOk;
            if (err)
            {
                ++nErr;
                if (lines == 1 && serial_has(kLineA)) ++nErrLine;
                if (com) s_torn = n; else s_pre = n;
            }
            else if (lines) ++nOtherLine;
        }
        tlog("  S: Ok! 뒤 이탈 %u · Write Error %u(줄 %u) · 그 밖의 줄 %u · 커밋 전 n=%d · 확인 절단 n=%d\n", nOk, nErr, nErrLine, nOtherLine, s_pre, s_torn);
        CHECK(nOk > 10 && s_pre > 0 && s_torn > 0, "전제: Ok! 뒤 이탈에 커밋 전과 확인 절단이 둘 다 있다");
        CHECK(nErr == nErrLine, "S1 완료 표시를 못 쓴 자리 전부: 번호를 실은 줄이 정확히 한 번");
        CHECK(nOtherLine == 0 && whole, "S2 그 밖(덤프 도중 이탈 · 커밋 뒤 소거 이탈 · 온전한 덤프)에는 줄이 없다");
    }
    // ── T: 때 — 접촉 뒤 700ms 전에는 안 나간다(`Ok!` 와는 실패음 0.8초 + 0.7초) ──
    {
        fail_pre();
        until(640);
        const uint8_t early = any_line();
        until(860);
        const uint8_t late = any_line();
        until(5000);
        CHECK(early == 0 && late == 1 && any_line() == 1, "T1 접촉 뒤 0.64초엔 없고 0.86초엔 있다 · 그 뒤로 되풀이하지 않는다");
        // PC 는 줄 안에 이 글자들이 **들었나**(세척관리)·같나(델파이)로 가른다 — 새 줄이 어느 것도 품지 않아야 한다
        static const char *const kKnown[] = {"PSOk", "Ok!", "Sm!", "Mw!", "Mr!", "Not W and D", "Not Washing", "Not Disinfection", "Not Patient Info",
                                             "No Complete", "Save Complete", "No ID", "MFRC522", "Firmware", ":", "SD "};
        uint8_t inside = 0;
        for (uint8_t i = 0; i < sizeof(kKnown) / sizeof(kKnown[0]); ++i) if (strstr(kLineA, kKnown[i])) ++inside;
        CHECK(inside == 0 && count("PSOk") == 1 && count("Ok!") == 1 && !serial_has("Not W and D"),
              "T2 줄이 기존 문구를 품지 않고 다른 신호(PSOk · Ok! · 거부)를 늘리지 않는다");
    }
    // ── R: 줄이 나가기 전에 다시 대서 완료됐으면 알리지 않는다 ──
    {
        fail_pre();
        until(200);
        contact(a);
        const bool ok = serial_has("Ok!") && completed() && committed(a) && !left(a);
        until(3000);
        CHECK(ok && any_line() == 0, "R1 0.2초 뒤 다시 대서 완료 → 줄 없음");
        // 또 실패하면 또 알린다
        fail_pre();
        until(1500);
        const uint8_t first = any_line();
        contact(a, s_pre);
        const bool again = failed();
        until(1500);
        CHECK(first == 1 && again && any_line() == 1, "R2 다시 댔는데 또 실패 → 또 한 번 알린다");
        // 다시 댄 덤프가 `Ok!` 전에 끊기면 알릴 것은 그대로 남는다
        fail_pre();
        until(200);
        contact(a, 20);
        const bool cutDump = !serial_has("Ok!");
        until(1500);
        CHECK(cutDump && any_line() == 1 && serial_has("Not Complete Write 0040"), "R3 다시 댄 덤프가 도중에 끊김 → 줄은 나간다");
    }
    // ── D: 확인만 끊긴 태그를 다시 대면 완료로 받는다(남은 칸 마저 소거) ──
    {
        bool okAll = true;
        static const uint16_t gap[] = {200, 3000, 50000};             // 줄이 나가기 전 · 나간 뒤 · 60초 직전
        for (uint8_t i = 0; i < 3; ++i)
        {
            fail_torn();
            const bool had = failed() && committed(a) && left(a);
            until(gap[i] > 3000 ? 3000 : gap[i]);
            if (gap[i] > 3000) { sim_advance_ms(gap[i] - 3000UL); run_loops(1); }
            contact(a);
            const bool good = had && completed() && !left(a) && !serial_has("Not W and D") && !serial_has("PSOk") && !serial_has("Ok!");
            until(2000);
            if (!good || any_line()) { okAll = false; tlog("  !D 간격 %u: had=%d 완료음=%u 거부=%d 남음=%d 줄=%u\n", gap[i], had, (unsigned)buzz_count(150), serial_has("Not W and D"), left(a), any_line()); }
        }
        CHECK(okAll, "D1 확인 절단 태그: 0.2초·3초·50초 뒤 다시 대면 완료음 · 남은 칸 소거 · 거부·덤프·줄 없음");
        // 한 번 완료로 받은 뒤에는 보통의 완료된 태그다
        contact(a);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0, "D2 그 뒤 또 대면 종전대로 Not W and D");
    }
    // ── N: 종전대로여야 하는 것 ──
    {
        fail_torn();
        until(1500);
        done_scope(b, 0x32, 41);
        set_process(b, Process{1, 0, 0, 0, 0, false, 0, 0});            // 세척·소독 안 한 다른 스코프
        contact(b);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0 && left(b), "N1 바로 뒤에 온 안 씻은 다른 스코프는 거부 · 칸 보존");
        until(300);
        set_process(b, Process{});                                      // 공정 칸이 통째로 0 인 다른 스코프도
        contact(b);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0 && left(b), "N1b 공정 칸이 0 인 다른 스코프도 거부(번호로 가른다)");

        fail_torn();
        until(1500);
        set_process(a, Process{1, 0, 0, 0, 0, false, 0, 0});            // 그 사이 게이트웨이에서 새 환자를 받았다
        memcpy(a.data[SECTOR2_PATIENT_KEY], "NEWKEY", 6);
        contact(a);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0 && memcmp(a.data[SECTOR2_PATIENT_KEY], "NEWKEY", 6) == 0 && get_process(a).Status == 1,
              "N2 그 사이 새 환자를 받은 태그는 거부 · 새 환자 칸 보존");

        fail_torn();
        until(1500);
        sim_advance_ms(60000UL);
        run_loops(1);
        contact(a);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0, "N3 60초가 지나면 종전대로 Not W and D");

        fail_torn();
        hard_reset(false, 2);
        serial_inject("Z", 1);
        GUARDED(serialEvent());
        run_loops(1);
        contact(a);
        CHECK(serial_has("Not W and D") && buzz_count(150) == 0, "N4 재부팅 뒤엔 종전대로 Not W and D");

        uint8_t issuedOk = 0;                                            // 태그를 새로 발급(같은 번호 · 세척관리 명령 / 설정기 JSON) — 완료된 태그로 받지 않는다
        for (uint8_t i = 0; i < 2; ++i)
        {
            static const char *const cmd[] = {"S40;SC;SER;", "{\"cmd\":\"cfg_new_tag\",\"type_id\":1,\"tag_type\":1,\"number\":40,\"id\":\"SC\",\"serial\":\"SER\"}"};
            fail_torn();
            until(200);
            logs_clear();
            card_place(&a);
            serial_inject(cmd[i], strlen(cmd[i]));
            GUARDED(serialEvent());
            card_remove();
            run_loops(4);
            s_end = g_ms;
            until(2000);
            const uint8_t lines = any_line();
            done_scope(a, 0x31, 40);                                     // 발급 결과와 무관하게 '공정 칸 0 · 같은 번호' 표본으로 본다
            set_process(a, Process{});
            contact(a);
            if (lines == 0 && serial_has("Not W and D") && buzz_count(150) == 0) ++issuedOk;
            else tlog("  !N5 %u: 줄=%u 거부=%d 완료음=%u\n", i, lines, serial_has("Not W and D"), (unsigned)buzz_count(150));
        }
        CHECK(issuedOk == 2, "N5 발급 명령(세척관리 · 설정기)이 오면 표지를 잊는다(줄 없음 · 거부)");
    }
    // ── C: 다른 스코프가 끼어도 번호로 알린다 ──
    {
        fail_pre();
        until(200);
        done_scope(b, 0x32, 41);
        contact(b);                                                     // 줄이 나가기 전에 다른 스코프가 정상 완료
        const bool bOk = serial_has("Ok!") && completed() && committed(b);
        until(640);
        const uint8_t early = any_line();
        until(1500);
        CHECK(bOk && early == 0 && any_line() == 1 && serial_has("Not Complete Write 0040\r\n"), "C1 다른 스코프가 끼면 그 접촉 뒤 700ms 에 앞 스코프 번호로 알린다");
        contact(a);
        CHECK(serial_has("Ok!") && completed(), "C2 알린 스코프를 다시 대면 완료");

        fail_pre();
        until(200);
        done_scope(b, 0x32, 41);
        contact(b, s_pre);
        until(3000);
        CHECK(any_line() == 1 && serial_has(kLineB), "C3 둘이 연달아 실패하면 나중 것만 알린다(한 칸 · 앞 것은 게이트웨이 No Complete 가 막는다)");
    }
    // ── E: 카드는 살아 있고 소거만 안 되는 상한 태그 = 완료는 됐다 → 줄 없음 ──
    {
        settle();
        done_scope(a, 0x31, 40);
        a.nackBlock = SECTOR2_PATIENT_KEY;
        contact(a);
        a.nackBlock = -1;
        const bool werr = failed() && committed(a);
        until(2000);
        CHECK(werr && any_line() == 0, "E1 소거만 실패한 Write Error 는 알리지 않는다(다시 대도 할 일이 없다)");
        settle();
        done_scope(a, 0x31, 40);
        a.nackBlock = SECTOR1_PROCESS;                                  // 카드가 살아 있는데 완료 표시만 안 써짐
        contact(a);
        a.nackBlock = -1;
        const bool miss = failed() && !committed(a);
        until(2000);
        CHECK(miss && any_line() == 1 && serial_has(kLineA), "E2 카드가 살아 있어도 완료 표시를 못 쓰면 알린다");
    }
    done();
    for (;;) {}
}
