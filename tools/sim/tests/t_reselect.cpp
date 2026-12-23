// 2.2.42 — 카드 쪽 오류(인증 실패·쓰기 거절 → 카드 대기) 뒤 같은 태그를 다시 골라 그 접촉 안에서 마친다.
//  현장: "됐다가 뗐는데 어쩔 때는 읽히고 두 번 세 번씩 될 때가 많다"(사장님 12-16) — 종전엔 한 번의 오류가 곧 실패였다.
//  지키는 것: 한 번짜리 오류는 회복 · 떠난 태그는 여전히 실패(거짓 성공 없음) · 다른 태그에는 손대지 않음 ·
//  떠난 태그에 동작마다 다시 고르며 기다리지 않음 · 서버 덤프는 0 블록 없이.
#include "common.h"

static SimCard a, b, mgr;

static uint8_t count_str(const char *hay, const char *needle)
{
    uint8_t n = 0;
    const size_t len = strlen(needle);
    for (const char *p = strstr(hay, needle); p; p = strstr(p + len, needle)) ++n;
    return n;
}
static void fresh(SimCard &t, uint8_t uid, int no)
{
    char id[8], ser[8];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{1, 0, 0, 0, 0, false, 0, 0});   // 게이트웨이를 거친 새 스코프
}
static bool started(const SimCard &t)
{
    const Process p = get_process(t);
    return p.WashingStatus == 1 && p.Rewrite == 1 && !ldt_eq(get_ldt(t, SECTOR2_WASHING_START), 0, 0, 0, 0, 0, 0);
}
static bool no_alert() { return !lcd_has("Write Error") && !lcd_has("Read Error") && !serial_has("AuthFailed"); }

// 실패음이 울리는 **동안** 태그를 뗐다 다시 댄다(첫 실패음 펄스가 끝날 때 · 다시 댄 태그는 정상)
static SimCard *s_retapCard;
static void retap_on_beep(uint16_t ms)
{
    if (ms != 100 || s_retapCard == nullptr) return;
    SimCard *t = s_retapCard;
    s_retapCard = nullptr;
    card_remove();
    t->failWriteAt = 0;
    t->failWriteTimes = 0;
    t->readErrBlock = -1;
    t->readErrTimes = 0;
    card_place(t);
}

// 세척기에 한 번 댔다 뗀다(4루프 ≈ 0.12초 — 짧은 접촉)
static void tap(SimCard &t, const char *name)
{
    logs_clear();
    touch(t);
    const Process p = get_process(t);
    tlog("  %-26s WS=%u RW=%u auth=%u read=%u write=%u lcd=[%s]\n", name, p.WashingStatus, p.Rewrite,
         t.authCount, t.readCount, t.writeCount, g_lcdLog);
}

static void done_scope(SimCard &t, uint8_t uid, int no)
{
    char id[8], ser[8];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{1, 1, 1, 1, 1, false, 0, 2});
    set_record(t, SECTOR2_WASHING_START, 3, DateTime(2026, 9, 27, 9, 0, 0));
    set_record(t, SECTOR3_WASHING_END, 3, DateTime(2026, 9, 27, 9, 4, 0));
    set_record(t, SECTOR5_DISINFECTION_START, 4, DateTime(2026, 9, 27, 9, 5, 0));
    set_record(t, SECTOR6_DISINFECTION_END, 4, DateTime(2026, 9, 27, 9, 23, 0));
    put_block(t, SECTOR2_PATIENT_KEY, "PKRS", 4);
    put_block(t, SECTOR15_EXAMINATION_SUBJECT, "SBRS", 4);
}
static char s_ref[2048];
static const char *dump_body()   // "PSOk" 뒤의 덤프 줄(태그 내용) — 같은 태그면 같아야 한다
{
    const char *p = strstr(g_serialOut, "PSOk");
    return p ? p : "";
}
static void dump(SimCard &t)
{
    logs_clear();
    serial_inject("Z", 1);
    touch(t);
}

int main()
{
    rtc_set(rel_date(9, 0, 0));
    boot('W');
    make_tag(mgr, 0x01, MANAGER_TYPE_TAG, 7, "ND01456", "KIMJH");
    touch(mgr);

    tlog("== 세척기 ==\n");
    fresh(a, 0x31, 31);
    uint32_t t0 = g_ms;
    tap(a, "정상");
    const uint32_t normalMs = g_ms - t0;
    CHECK(started(a) && no_alert(), "기준: 정상 접촉 = 세척 시작");
    const uint16_t opsAuth = a.authCount, opsRead = a.readCount, opsWrite = a.writeCount;

    // 한 번짜리 카드 쪽 오류 — 종전엔 전부 실패(AuthFailed · Read Error · Write Error)
    const struct { const char *name; int16_t auth, write; } once[] = {
        {"첫 인증 1회 실패", 1, 0}, {"둘째 인증 1회 실패", 2, 0}, {"셋째 인증 1회 실패", 3, 0},
        {"첫 쓰기 1회 거절", 0, 1}, {"셋째 쓰기 1회 거절", 0, 3},
    };
    for (const auto &c : once)
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x32, 32);
        a.failAuthAt = c.auth;
        a.failWriteAt = c.write;
        const uint16_t w0 = g_wakeups;
        tap(a, c.name);
        char label[64];
        snprintf(label, sizeof(label), "%s → 같은 접촉에서 세척 시작(경고 없음)", c.name);
        CHECK(started(a) && no_alert(), label);
        snprintf(label, sizeof(label), "%s → 다시 고르기는 한 번(WUPA ≤ 2)", c.name);
        CHECK(g_wakeups - w0 <= 2, label);
        snprintf(label, sizeof(label), "%s → 동작 수 = 정상 + 재시도분만(쓰기 ≤ 정상+1)", c.name);
        CHECK(a.writeCount <= opsWrite + 1 && a.readCount <= opsRead + 2 && a.authCount <= opsAuth + 2, label);
    }

    // 리더 쪽 수신 오류 2회 — 카드는 인증 상태로 남는다(평문 WUPA 하나는 카드를 대기로만 돌린다 → 둘째 WUPA 가 깨운다)
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x38, 38);
        a.readErrBlock = SECTOR1_TAG_SERIAL;
        a.readErrTimes = 2;
        tap(a, "수신 오류 2회");
        CHECK(started(a) && no_alert(), "수신 오류 2회(카드는 인증 상태) → 둘째 WUPA 로 다시 골라 세척 시작");
    }

    // 가장자리에서 잡힌 태그 — 첫 읽기 중 잠깐 전원을 잃었다가(다시 고르기도 실패) 100ms 재시도 때 가까워져 있다.
    //  종전엔 재시도가 다시 고르지 않아 인증 실패로 끝났다(main 의 "[5차 판정] 인증 실패엔 무효").
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x37, 37);
        a.removeAfterOps = 1;   // 회사 블록 인증 뒤 읽기에서 떠남
        a.awayMs = 50;
        tap(a, "가장자리(잠깐 떠남)");
        CHECK(started(a) && no_alert(), "가장자리에서 잡힌 태그 → 100ms 재시도에서 다시 골라 세척 시작");
    }

    // 접촉이 끊겼다 — 다시 고르기가 안 되면 여전히 실패(거짓 성공 없음) · 남은 동작에 기다리지 않음
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x33, 33);
        a.failWriteAt = 2;
        a.leaveAtFail = true;
        const uint16_t w0 = g_wakeups;
        logs_clear();
        card_place(&a);
        run_loops(4);
        run_loops(4);   // 이미 떠났다(fake 가 떼었다)
        const Process p = get_process(a);
        tlog("  떠남: WS=%u RW=%u WUPA=%u lcd=[%s]\n", p.WashingStatus, p.Rewrite, (unsigned)(g_wakeups - w0), g_lcdLog);
        CHECK(p.Rewrite == 0 && buzz_count(50) == 0 && lcd_has("Write Error"), "떠난 태그 = 커밋 없음 · 성공음 없음 · Write Error");
        CHECK(g_wakeups - w0 <= 2, "떠난 태그에 동작마다 다시 고르지 않는다(WUPA ≤ 2)");
        card_remove();

        // 다음 태그는 새 세션 — 떠난 표시가 남으면 첫 읽기가 곧바로 실패해 100ms 재시도로만 산다(시간이 늘어난다)
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x39, 39);
        t0 = g_ms;
        tap(a, "떠난 다음 태그");
        const uint32_t nextMs = g_ms - t0;
        tlog("  정상 접촉 %lums · 떠난 다음 접촉 %lums\n", (unsigned long)normalMs, (unsigned long)nextMs);
        // 가짜 millis 는 부를 때마다 1ms 간다 — 시계를 몇 번 더 읽는 차이는 넘기고, 100ms 재시도가 끼었는지만 본다.
        CHECK(started(a) && nextMs < normalMs + 50, "떠난 다음 태그 = 새 세션(정상 접촉과 같은 시간 · 재시도 없음)");
    }

    // 다른 태그가 함께 있으면 A 의 세션을 그 태그에 이어 쓰지 않는다(같은 UID 만) — B 는 종전처럼 제 접촉으로 따로 처리된다.
    //  (겹쳐 올림은 현장에 없다 — 사장님 09-27. 안전 관문만 잠근다.)
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x34, 34);
        fresh(b, 0x35, 35);
        a.failWriteAt = 2;
        a.leaveAtFail = true;
        logs_clear();
        card_place(&a);
        card_place2(&b);
        run_loops(1);                                   // A 의 접촉 한 번(실패까지)
        const bool aFailed = lcd_has("Write Error");
        const bool bUntouchedInA = b.writeCount == 0;   // A 의 세션 동안 B 에 쓴 것이 없다
        run_loops(7);
        const Process pa = get_process(a), pb = get_process(b);
        tlog("  다른 태그: A RW=%u 실패알림=%d · A 세션 중 B 쓰기 0=%d · 뒤에 B WS=%u RW=%u\n", pa.Rewrite, aFailed,
             bUntouchedInA, pb.WashingStatus, pb.Rewrite);
        CHECK(pa.Rewrite == 0 && aFailed, "UID 다름: 떠난 A 는 실패로 알린다(B 로 이어 쓰지 않는다)");
        CHECK(bUntouchedInA, "UID 다름: A 의 세션 동안 B 에는 쓰기 0");
        CHECK(started(b), "UID 다름: B 는 종전처럼 다음 Poll 에서 제 접촉으로 처리된다(재우지 않는다)");
        card_remove();
        card_remove2();
        run_loops(4);
    }

    // 키가 다른 카드(출입카드 등) — 다시 골라도 인증이 안 되니 한 번의 실패로 끝난다
    {
        sim_advance_ms(10UL * 1000);
        SimCard f;
        card_init_foreign(f, 0x36);
        logs_clear();
        buzz_clear();
        const uint16_t w0 = g_wakeups;
        touch(f);
        tlog("  출입카드: AuthFailed=%u 짧은음=%u WUPA=%u auth=%u\n", count_str(g_serialOut, "AuthFailed"),
             buzz_count(100), (unsigned)(g_wakeups - w0), f.authCount);
        CHECK(buzz_count(100) == 4 && buzz_count(50) == 0, "출입카드: 실패 알림 한 번(짧게 4회)");
        CHECK(f.writeCount == 0, "출입카드: 쓰기 0");
    }

    tlog("== 실패 뒤 다시 댐 ==\n");
    // 실패음을 듣고 바로 다시 댄 태그 — 종전엔 '같은 접촉' 으로 먹혀 세 번째에야 됐다(사장님 12-16 "두 번 세 번씩")
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x61, 61);
        a.failWriteAt = 1;
        a.failWriteTimes = 60;                    // 첫 접촉은 끝내 실패
        logs_clear();
        s_retapCard = &a;
        g_onBuzzPulse = retap_on_beep;
        card_place(&a);
        run_loops(1);                             // 실패 + 실패음(그 도중에 다시 댄다)
        g_onBuzzPulse = nullptr;
        const bool failed = lcd_has("Write Error") && s_retapCard == nullptr;
        run_loops(6);
        card_remove();
        run_loops(4);
        tlog("  실패음 중 다시 댐: 첫 실패=%d · 뒤 WS=%u RW=%u\n", failed, get_process(a).WashingStatus, get_process(a).Rewrite);
        CHECK(failed && started(a), "실패음 중에 다시 댄 태그 → 새 접촉으로 처리(세 번째까지 안 감)");
    }
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x62, 62);
        a.failWriteAt = 1;
        a.failWriteTimes = 60;
        logs_clear();
        card_place(&a);
        run_loops(1);
        card_remove();
        run_loops(1);                             // 아주 잠깐 뗐다(종전 판정은 세 loop 를 떼야 새 접촉)
        a.failWriteAt = 0;
        a.failWriteTimes = 0;
        card_place(&a);
        run_loops(6);
        card_remove();
        run_loops(4);
        CHECK(lcd_has("Write Error") && started(a), "실패 뒤 잠깐 떼고 다시 댄 태그 → 새 접촉으로 처리");
    }
    // 읽기 실패(Read Error)도 같다 — 태그 정보 블록을 끝내 못 읽은 접촉
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x65, 65);
        a.readErrBlock = SECTOR1_TAG_SERIAL;
        a.readErrTimes = 60;
        logs_clear();
        s_retapCard = &a;
        g_onBuzzPulse = retap_on_beep;
        card_place(&a);
        run_loops(1);
        g_onBuzzPulse = nullptr;
        const bool failed = lcd_has("Read Error") && s_retapCard == nullptr;
        run_loops(6);
        card_remove();
        run_loops(4);
        CHECK(failed && started(a), "읽기 실패음 중에 다시 댄 태그 → 새 접촉으로 처리");
    }
    // 첫 읽기(회사 블록) 실패도 — main 의 이른 종료 경로
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x66, 66);
        a.readErrBlock = SECTOR0_COMPANY;
        a.readErrTimes = 60;
        logs_clear();
        s_retapCard = &a;
        g_onBuzzPulse = retap_on_beep;
        card_place(&a);
        run_loops(1);
        g_onBuzzPulse = nullptr;
        const bool failed = lcd_has("ReadFailed") && s_retapCard == nullptr;
        run_loops(6);
        card_remove();
        run_loops(4);
        tlog("  첫 읽기 실패음 중 다시 댐: 첫 실패=%d · 뒤 WS=%u\n", failed, get_process(a).WashingStatus);
        CHECK(failed && started(a), "첫 읽기 실패음 중에 다시 댄 태그 → 새 접촉으로 처리");
    }
    // 실패 뒤 **들고 있는** 태그는 다시 처리하지 않는다 — 실패 순간 재워 둔다(올려 둔 태그는 한 번만 · 종전 계약)
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x63, 63);
        a.failWriteAt = 1;
        a.failWriteTimes = 60;
        logs_clear();
        buzz_clear();
        card_place(&a);
        run_loops(1);
        a.failWriteAt = 0;                        // 다시 처리되면 이번엔 성공할 태그 — 처리됐는지가 드러난다
        a.failWriteTimes = 0;
        run_loops(30);                            // 약 1초 들고 있다
        card_remove();
        run_loops(4);
        tlog("  실패 뒤 들고 있음: WS=%u 실패음 펄스=%u\n", get_process(a).WashingStatus, buzz_count(100));
        CHECK(!started(a) && buzz_count(100) == 4, "실패 뒤 들고 있는 태그는 다시 처리하지 않는다(실패음 한 번)");
    }
    // 성공한 접촉은 종전 그대로 — 곧바로 다시 대도 같은 접촉(한 번만 처리)
    {
        sim_advance_ms(10UL * 1000);
        fresh(a, 0x64, 64);
        logs_clear();
        card_place(&a);
        run_loops(1);
        card_remove();
        card_place(&a);                           // 성공음 중에 다시 댐
        run_loops(6);
        card_remove();
        run_loops(4);
        const uint8_t n = count_str(g_lcdLog, "00064");
        tlog("  성공 뒤 곧바로 다시 댐: 처리 %u회\n", n);
        CHECK(started(a) && n == 1, "성공한 접촉 뒤 곧바로 다시 댄 태그는 종전대로 한 번만 처리");
    }

    tlog("== 서버 덤프 ==\n");
    rtc_set(DateTime(REL_YMD, 12, 0, 0));
    hard_reset();
    deviceOption.SetType('S');
    hard_reset();
    serial_inject("Z", 1);
    GUARDED(serialEvent());
    run_loops(1);
    {
        done_scope(a, 0x41, 41);
        dump(a);
        strncpy(s_ref, dump_body(), sizeof(s_ref) - 1);
        tlog("  기준 덤프 %u자\n", (unsigned)strlen(s_ref));
        CHECK(serial_has("Ok!") && get_process(a).WashingStatus == 0, "기준: 정상 덤프 = Ok! · 태그 초기화");
        CHECK(strlen(s_ref) > 300 && strstr(s_ref, "504B5253"), "기준 덤프가 비지 않았다(환자 키 PKRS 가 들어 있다 — 비교가 헛되지 않게)");
        const uint16_t baseAuth = a.authCount;

        // 덤프 중간 인증 한 번 실패 — 종전엔 그 블록이 0 으로 나가고 Ok! 없이 실패
        done_scope(a, 0x41, 41);
        a.failAuthAt = baseAuth / 2;
        dump(a);
        tlog("  덤프 중 인증 실패(%u번째): Ok!=%d 같은 덤프=%d WS=%u\n", (unsigned)(baseAuth / 2), serial_has("Ok!"),
             strcmp(dump_body(), s_ref) == 0, get_process(a).WashingStatus);
        CHECK(serial_has("Ok!") && strcmp(dump_body(), s_ref) == 0, "덤프 중 인증 1회 실패 → 같은 덤프 · Ok!(0 블록 없음)");
        CHECK(get_process(a).WashingStatus == 0, "덤프 중 인증 1회 실패 → 태그 초기화까지");

        // 덤프 중간에 떠났다 — 실패 · 남은 블록마다 기다리지 않는다
        done_scope(a, 0x41, 41);
        a.removeAfterOps = 8;
        const uint16_t w0 = g_wakeups, n0 = g_noCardOps;
        dump(a);
        tlog("  덤프 중 떠남: Ok!=%d WUPA=%u 없는 태그에 동작=%u\n", serial_has("Ok!"), (unsigned)(g_wakeups - w0),
             (unsigned)(g_noCardOps - n0));
        CHECK(!serial_has("Ok!"), "덤프 중 떠난 태그 → Ok! 없음");
        CHECK(g_wakeups - w0 <= 2, "덤프 중 떠난 태그 → 남은 블록마다 다시 고르지 않는다(WUPA ≤ 2)");
        CHECK(g_noCardOps - n0 <= 3, "덤프 중 떠난 태그 → 남은 블록마다 응답 시한을 기다리지 않는다(없는 태그에 동작 ≤ 3)");
    }

    done();
    return 0;
}
