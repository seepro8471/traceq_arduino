// 세척기(W) + RFID 폴링 — A P2-1(올려 둔 카드 재처리) · B P2-1(세척 시작 실패 알림) 재현 + 회귀.
#include "common.h"

// ★카드 실체는 2장만 두고 돌려쓴다(시나리오가 전부 순차) — 시뮬 RAM 을 넘기면 스택과 겹쳐 시험이 조용히 틀린다.
static SimCard mgr, c1, c2;
static SimCard &foreign = c1, &a = c2, &b = c1, &c = c2, &d = c1, &e = c2;

static uint8_t count_str(const char *hay, const char *needle)
{
    uint8_t n = 0;
    const size_t len = strlen(needle);
    for (const char *p = strstr(hay, needle); p; p = strstr(p + len, needle)) ++n;
    return n;
}
static void fresh(SimCard &t, uint8_t uid, int no, uint8_t status = 1)
{
    char id[8], ser[8];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{status, 0, 0, 0, 0, false, 0, 0});
}

int main()
{
    rtc_set(DateTime(2026, 9, 22, 9, 0, 0));
    boot('W');
    make_tag(mgr, 0x01, MANAGER_TYPE_TAG, 7, "ND01456", "KIMJH");
    touch(mgr);

    // ── [A P2-1] 키가 다른 카드를 올려 두면 한 번만 처리(사유 1회) ──
    {
        card_init_foreign(foreign, 0x09);
        logs_clear();
        card_place(&foreign);
        run_loops(30);
        card_remove();
        run_loops(4);
        const uint8_t n = count_str(g_serialOut, "AuthFailed");
        tlog("  타사 카드 30루프: AuthFailed %u회\n", n);
        CHECK(n == 1, "A2-1: 타사 카드 올려 둠 → 1회만 처리");
    }
    // ── [A P2-1] HaltA 프레임이 유실돼도 올려 둔 태그를 다시 처리하지 않는다 ──
    {
        fresh(a, 0x21, 21);
        a.loseHalt = true;
        logs_clear();
        card_place(&a);
        run_loops(12);
        card_remove();
        run_loops(4);
        const Process p = get_process(a);
        const uint8_t n = count_str(g_lcdLog, "00021");
        const int32_t dur = (DefaultRtc::ToDateTime(get_ldt(a, SECTOR3_WASHING_END)) -
                             DefaultRtc::ToDateTime(get_ldt(a, SECTOR2_WASHING_START))).totalseconds();
        tlog("  HaltA 유실: 처리 %u회, RW=%u, 세척시간 %ld초\n", n, p.Rewrite, (long)dur);
        CHECK(n == 1, "A2-1: HaltA 유실 → 1회만 처리");
        CHECK(dur >= 4L * 60 && dur < 5L * 60, "A2-1: HaltA 유실 → 세척 0분 종료 없음(자동종료 4분+초 유지)");
    }
    // ── [A P2-1] 커밋 뒤 쓰기 실패(카드 IDLE)로 끝나도 올려 둔 태그를 다시 처리하지 않는다 ──
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(b, 0x22, 22);
        b.failWriteAt = 5;                              // 시작(1) 키(2) 이름(3) Process(4) 자동종료(5)
        b.failWriteTimes = 3;                           // 카드는 그대로인데 끝내 안 된다(2.2.42 — 한 번이면 다시 골라 회복)
        logs_clear();
        card_place(&b);
        run_loops(12);
        card_remove();
        run_loops(4);
        const uint8_t n = count_str(g_lcdLog, "00022");
        tlog("  커밋 뒤 실패: 처리 %u회, RW=%u\n", n, get_process(b).Rewrite);
        CHECK(n == 1, "A2-1: 커밋 뒤 실패 → 1회만 처리(즉시 '종료' 로 재처리 없음)");
    }
    // ── [회귀] 떼었다 다시 대면 다시 처리된다 ──
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(c, 0x23, 23);
        logs_clear();
        touch(c);
        sim_advance_ms(60UL * 1000);
        touch(c);
        const uint8_t n = count_str(g_lcdLog, "00023");
        const int32_t dur = (DefaultRtc::ToDateTime(get_ldt(c, SECTOR3_WASHING_END)) -
                             DefaultRtc::ToDateTime(get_ldt(c, SECTOR2_WASHING_START))).totalseconds();
        tlog("  재접촉: 처리 %u회, 세척시간 %ld초\n", n, (long)dur);
        CHECK(n == 2, "회귀: 떼고 다시 대면 다시 처리");
        CHECK(dur >= 60 && dur <= 62, "회귀: 두 번째 접촉 = 세척 종료");
    }
    // ── [회귀] 정상 태그는 올려 둬도 1회만(HALT) ──
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(d, 0x24, 24);
        logs_clear();
        card_place(&d);
        run_loops(20);
        card_remove();
        run_loops(4);
        CHECK(count_str(g_lcdLog, "00024") == 1, "회귀: 정상 태그 올려 둠 → 1회만");
    }
    // ── [B P2-1] 세척 시작 기록 실패를 성공으로 알리지 않는다 ──
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(e, 0x25, 25, 1);
        e.failWriteAt = 2;                              // 시작기록(1) 다음 매니저 키(2) 실패
        e.failWriteTimes = 3;                           // 끝내 실패(2.2.42 — 한 번이면 다시 골라 회복)
        rtc.ClearAlarm(1);
        logs_clear();
        touch(e, 1, 4);
        const Process p = get_process(e);
        tlog("  세척 시작 실패: RW=%u buzz50=%u alarm=%d\n", p.Rewrite, buzz_count(50), rtc.HasAlarm(1));
        CHECK(p.Rewrite == 0, "B2-1W: 실패한 시작은 커밋 안 됨");
        CHECK(buzz_count(50) == 0, "B2-1W: 실패인데 성공음 없음");
        CHECK(!rtc.HasAlarm(1), "B2-1W: 실패인데 알람 등록 없음");
        CHECK(lcd_has("Write Error"), "B2-1W: LCD 에 Write Error");
        e.failWriteAt = 0;
        e.writeCount = 0;
        logs_clear();
        touch(e);
        CHECK(get_process(e).Rewrite == 1 && rtc.HasAlarm(1), "B2-1W: 재접촉 → 정상 시작");
    }
    // ── [09-23 결정] 세척기도 2초 안에 다시 대면 종료가 아니라 시작 다시 하기(소독기와 같음) ──
    {
        SimCard &f = c1;
        sim_advance_ms(10UL * 60 * 1000);
        fresh(f, 0x26, 26);
        touch(f, 1, 4);                                // 시작
        touch(f, 1, 4);                                // 1초 안에 떼었다 다시 댐
        const int32_t dur = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                             DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        tlog("  세척기 더블터치: RW=%u, 세척시간 %ld초, alarm=%d\n", get_process(f).Rewrite, (long)dur, rtc.HasAlarm(1));
        CHECK(get_process(f).Rewrite == 1 && dur >= 4L * 60 && dur < 5L * 60, "세척기 더블터치 → 0분 종료 아님(시작 유지)");
        CHECK(rtc.HasAlarm(1), "세척기 더블터치 → 알람 유지");
        sim_advance_ms(12UL * 1000);
        touch(f);                                      // 12초 뒤 → 정상 종료 (창 밖)
        const int32_t dur2 = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                              DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        CHECK(dur2 >= 10 && dur2 < 20 && !rtc.HasAlarm(1), "회귀: 창 밖(12초)에 대면 종료");
        // 세척기 쪽 창 배선 — 사장님 10-09: 재시작 창 2초. 시작 5초 뒤 재접촉은 **종료**(5초짜리 세척 · 알람 해제 — 15차엔 10초 창이라 재시작이었다)
        fresh(f, 0x27, 27);
        touch(f, 1, 4);
        sim_advance_ms(5000);
        touch(f);
        const int32_t dur3 = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                              DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        tlog("  세척기 5초 재접촉: RW=%u 세척시간 %ld초 alarm=%d\n", get_process(f).Rewrite, (long)dur3, rtc.HasAlarm(1));
        CHECK(get_process(f).Rewrite == 1 && dur3 >= 4 && dur3 < 10 && !rtc.HasAlarm(1),
              "세척 시작 5초 뒤 재접촉은 종료(사장님 10-09 창 2초 · 세척기 배선 — 창이 10초면 재시작이 되어 세척시간 4분·알람 유지로 빨강)");
        // 창 안(0.3초) 재접촉은 재시작 — 자동 종료 4분·알람 유지(창 0초 변이를 잡는다)
        fresh(f, 0x28, 28);
        touch(f, 1, 4);
        sim_advance_ms(300);
        touch(f);
        const int32_t dur4 = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                              DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        tlog("  세척기 0.3초 재접촉: 세척시간 %ld초 alarm=%d\n", (long)dur4, rtc.HasAlarm(1));
        CHECK(dur4 >= 4L * 60 && dur4 < 5L * 60 && rtc.HasAlarm(1), "세척 시작 2초 안 재접촉은 재시작(자동 종료 4분·알람 유지)");
        // 창의 **경계**(18차 잠금) — 초 차이 1 = 재시작 · 2 = 종료. 위 표본(0.3초·5초·12초)만으로는 창을 3초로 바꿔도 초록이었다.
        //  시각은 박지 않고 태그에 적힌 시작에서 +1·+2초로 시계를 다시 맞춘다.
        sim_advance_ms(10UL * 60 * 1000);
        fresh(f, 0x29, 29);
        touch(f, 1, 4);
        const DateTime s5 = DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START));
        const bool started5 = get_process(f).Rewrite == 1 && rtc.HasAlarm(1);
        sim_advance_ms(2100);   // 실제 시간도 2초 넘게 — '성공음 뒤 2초'(12-18 RAM 표지)를 빼고 태그 창만 본다
        rtc_set(DateTime(s5.unixtime() + 1));
        touch(f);
        const int32_t dur5 = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                              DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        const bool alarm5 = rtc.HasAlarm(1);
        sim_advance_ms(10UL * 60 * 1000);
        fresh(f, 0x2A, 30);
        touch(f, 1, 4);
        const DateTime s6 = DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START));
        sim_advance_ms(2100);   // 위와 같다(태그 창만)
        rtc_set(DateTime(s6.unixtime() + 2));
        touch(f);
        const int32_t dur6 = (DefaultRtc::ToDateTime(get_ldt(f, SECTOR3_WASHING_END)) -
                              DefaultRtc::ToDateTime(get_ldt(f, SECTOR2_WASHING_START))).totalseconds();
        tlog("  창 경계: +1초 세척시간 %ld초 alarm=%d · +2초 세척시간 %ld초 alarm=%d\n", (long)dur5, alarm5, (long)dur6, rtc.HasAlarm(1));
        CHECK(started5 && dur5 >= 4L * 60 && dur5 < 5L * 60 && alarm5, "창 경계: 태그 시작 + 1초 재접촉은 재시작(자동 종료 4분·알람 유지)");
        CHECK(dur6 >= 2 && dur6 < 5 && !rtc.HasAlarm(1), "창 경계: 태그 시작 + 2초 재접촉은 종료(창은 2초 '안' — 차이 2 는 밖 · 알람 해제)");
    }
    // ── [3차 B] 세척기: 커밋은 됐는데 확인 읽기 실패(Write Error) → 곧바로 다시 대면 재시작 ──
    {
        SimCard &v = c2;
        sim_advance_ms(10UL * 60 * 1000);
        fresh(v, 0x27, 27, 1);
        v.readErrBlock = SECTOR1_PROCESS;
        v.readErrSkip = 1;
        v.readErrTimes = 3;
        rtc.ClearAlarm(1);
        logs_clear();
        touch(v, 1, 4);
        CHECK(get_process(v).Rewrite == 1 && !lcd_has("Write Error") && rtc.HasAlarm(1),
              "5차C(W): 공정 쓰기가 카드에 닿았으면 확인 읽기가 3회 실패해도 성공(재읽기 폴백 · 표본은 시작의 첫 공정 쓰기 — Write Error 아님·알람 있음)");
        touch(v, 1, 4);
        const int32_t dur = (DefaultRtc::ToDateTime(get_ldt(v, SECTOR3_WASHING_END)) -
                             DefaultRtc::ToDateTime(get_ldt(v, SECTOR2_WASHING_START))).totalseconds();
        tlog("  세척기 확인 실패 뒤 재접촉: 세척시간 %ld초 alarm=%d\n", (long)dur, rtc.HasAlarm(1));
        CHECK(dur >= 4L * 60 && dur < 5L * 60 && rtc.HasAlarm(1), "3차B(W): 재접촉 = 재시작(1초 종료 아님)");
    }
    tlog("  resets=%u\n", g_resetCount);
    done();
    for (;;) {}
}
