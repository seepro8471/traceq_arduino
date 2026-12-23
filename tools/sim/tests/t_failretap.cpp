// 사장님 12-23 — 시작의 **실패음**이 끝나고 2초 안에 같은 스코프를 다시 대면 종료가 아니라 재시작(세척기·소독기).
//  종전엔 성공음 뒤만 막아(12-18), 시작이 태그에 적힌 채 실패음이 난 접촉 뒤 다시 대면 성공음과 함께 몇 초짜리 종료가 됐다
//  (알람 꺼짐 · 소독 횟수 −1). 자리는 둘: ① 첫 시작의 커밋은 닿고 확인만 끊김 ② 성공음 뒤 2초 안의 재접촉이 끊김.
//  접촉이 끊기는 **모든 자리**를 훑는다. 막으면 안 되는 것(2초 뒤 · 묵은 표지 · 실패한 종료 · 다른 스코프)도 같이 잠근다.
#include "common.h"

static SimCard mgr, a, b;
static uint32_t s_soundEnd;

static int32_t span_s(const SimCard &t, uint8_t from, uint8_t to)
{
    return (DefaultRtc::ToDateTime(get_ldt(t, to)) - DefaultRtc::ToDateTime(get_ldt(t, from))).totalseconds();
}
static int32_t wash_s(const SimCard &t) { return span_s(t, SECTOR2_WASHING_START, SECTOR3_WASHING_END); }
static int32_t dis_s(const SimCard &t) { return span_s(t, SECTOR5_DISINFECTION_START, SECTOR6_DISINFECTION_END); }
static int group_of(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL], sizeof(d));
    return d.GroupNumber;
}
static void fresh_w(SimCard &t, uint8_t uid, int no)              // 게이트웨이를 거친 새 스코프
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{1, 0, 0, 0, 0, false, 0, 0});
}
static void fresh_d(SimCard &t, uint8_t uid, int no, const DateTime &at)   // 세척을 마친 스코프
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{1, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, at - TimeSpan(30 * 60));
    set_record(t, SECTOR3_WASHING_END, 1, at - TimeSpan(26 * 60));
}
// 한 번 댔다 뗀다 — cut > 0 이면 카드 동작 cut 번 뒤에 이탈. s_soundEnd = 처리(소리 포함)가 끝난 순간.
static void contact(SimCard &t, int16_t cut = 0)
{
    logs_clear();
    buzz_clear();
    t.opCount = 0;
    t.removeAfterOps = cut;
    card_place(&t);
    run_loops(1);
    s_soundEnd = g_ms - 30;
    card_remove();
    t.removeAfterOps = 0;
    run_loops(4);
}
static void wait_after_sound(uint32_t ms)
{
    const uint32_t passed = g_ms - s_soundEnd;
    if (ms > passed) sim_advance_ms(ms - passed);
}
static bool fail_beep() { return buzz_count(100) == 4 && buzz_count(50) == 0; }
static bool started_w(const SimCard &t) { const Process p = get_process(t); return p.WashingStatus == 1 && p.Rewrite == 1; }
static bool started_d(const SimCard &t) { const Process p = get_process(t); return p.DisinfectionStatus == 1 && p.Rewrite == 2; }

// 시작이 태그에 적힌 채 실패음이 나는 이탈 자리(커밋 확인 절단)를 찾는다 — 못 찾으면 0.
static int16_t torn_commit_w(uint8_t uid, int no)
{
    for (int16_t n = 1; n < 60; ++n)
    {
        sim_advance_ms(20000UL);
        rtc.ClearAlarm(1);
        fresh_w(a, uid, no);
        contact(a, n);
        if (a.opCount <= (uint16_t)n) return 0;
        if (fail_beep() && started_w(a)) return n;
    }
    return 0;
}

// 이탈 자리 전부 × (첫 시작 · 재시작) × 초 위상 × 실패음 뒤 간격
static void sweep(bool dis, bool second, uint16_t phaseMs, uint16_t gapMs)
{
    const uint8_t slot = dis ? 2 : 1;
    uint8_t cuts = 0, landed = 0, ended = 0, bad = 0;
    int16_t countErr = 0;
    for (uint8_t n = 1; n < 60; ++n)
    {
        sim_advance_ms(20000UL);
        rtc.ClearAlarm(slot);
        rtc_set(rel_date(10, 0, 0));
        sim_advance_ms(phaseMs);
        if (dis) fresh_d(a, 0x40 + n, 40, rel_date(10, 0, 0));
        else     fresh_w(a, 0x40 + n, 40);
        const int c0 = disinfectionOption.GetCount();
        if (second) { contact(a); wait_after_sound(1000); }      // 첫 시작 성공 → 1초 뒤 재접촉
        contact(a, n);
        if (a.opCount <= n) break;                               // 더는 안 끊긴다
        ++cuts;
        if (!fail_beep()) { ++bad; continue; }
        if (dis ? started_d(a) : started_w(a)) ++landed;
        wait_after_sound(gapMs);
        contact(a);
        const int32_t dur = dis ? dis_s(a) : wash_s(a);
        if (buzz_count(50) != 1) ++bad;
        else if (dur < 60 || !rtc.HasAlarm(slot)) ++ended;       // 몇 초짜리 종료
        if (dis) countErr += (int16_t)(disinfectionOption.GetCount() - c0 - 1);
    }
    char name[120];
    snprintf(name, sizeof(name), "%c %s이탈 전 자리 · 위상 %u · 실패음 뒤 %ums = 시작(종료 0 · 알람 · 횟수)", dis ? 'D' : 'W',
             second ? "재시작 " : "첫 시작 ", phaseMs, gapMs);
    tlog("  %c%u 위상%u %ums: 이탈 %u(시작 적힘 %u) → 종료 %u · 기타 %u · 횟수오차 %d\n", dis ? 'D' : 'W', second, phaseMs, gapMs,
         cuts, landed, ended, bad, countErr);
    // 전제: 첫 시작은 커밋 확인 절단이 꼭 하나 · 재시작은 이탈 자리 전부가 '시작 적힘'
    CHECK(cuts >= 20 && landed == (second ? cuts : 1) && ended == 0 && bad == 0 && countErr == 0, name);
}

int main()
{
    const uint16_t phase[2] = {0, 800}, gap[2] = {1000, 1800};
    // ════ 세척기 ════
    rtc_set(rel_date(9, 0, 0));
    boot('W');
    make_tag(mgr, 0x01, MANAGER_TYPE_TAG, 7, "ND01456", "KIMJH");
    touch(mgr);
    for (uint8_t i = 0; i < 8; ++i) sweep(false, i & 4, phase[(i >> 1) & 1], gap[i & 1]);

    // N1 실패음 뒤 2.3초 → 종료(창은 2초까지)
    rtc_set(rel_date(10, 30, 0));
    {
        const int16_t n = torn_commit_w(0x21, 21);
        wait_after_sound(2300);
        contact(a);
        tlog("  N1 자리 %d · 세척 %ld초 · alarm=%d\n", n, (long)wash_s(a), rtc.HasAlarm(1));
        CHECK(n > 0 && buzz_count(50) == 1 && wash_s(a) < 60 && !rtc.HasAlarm(1), "N1 실패음 뒤 2.3초 재접촉 = 종료(창은 실패음 뒤 2초까지)");
    }
    // N2 시작한 지 오래된 스코프의 종료 접촉이 읽다 끊긴 뒤 다시 대면 종료 — 묵은 표지를 되살리지 않는다(회사 블록 · 처리 중 두 자리)
    for (uint8_t k = 0; k < 2; ++k)
    {
        sim_advance_ms(20000UL);
        fresh_w(a, 0x22 + k, 22 + k);
        contact(a);
        const bool ok = started_w(a) && rtc.HasAlarm(1);
        sim_advance_ms(10000UL);
        contact(a, k ? 4 : 1);
        const bool failed = fail_beep() && rtc.HasAlarm(1);
        wait_after_sound(1000);
        contact(a);
        tlog("  N2[%u] 전제=%d/%d · 세척 %ld초 · alarm=%d\n", k, ok, failed, (long)wash_s(a), rtc.HasAlarm(1));
        CHECK(ok && failed && buzz_count(50) == 1 && wash_s(a) >= 10 && wash_s(a) < 60 && !rtc.HasAlarm(1),
              k ? "N2 10초 뒤 종료 접촉이 처리 중 읽다 끊김 → 1초 뒤 재접촉 = 종료(묵은 표지 안 살아남)"
                : "N2 10초 뒤 종료 접촉이 첫 읽기에서 끊김 → 1초 뒤 재접촉 = 종료(묵은 표지 안 살아남)");
    }
    // N3 종료 **쓰기**가 실패한 뒤 다시 대면 종료 — 실패한 종료는 표지를 안 세운다
    {
        sim_advance_ms(20000UL);
        fresh_w(a, 0x24, 24);
        contact(a);
        sim_advance_ms(10000UL);
        int16_t n = 5;
        for (; n < 30; ++n)
        {
            contact(a, n);
            if (fail_beep() && lcd_has("Write Error")) break;
            sim_advance_ms(3000UL);
        }
        const bool failed = fail_beep() && lcd_has("Write Error") && rtc.HasAlarm(1);
        wait_after_sound(1000);
        contact(a);
        tlog("  N3 자리 %d 전제=%d · 세척 %ld초 · alarm=%d\n", n, failed, (long)wash_s(a), rtc.HasAlarm(1));
        CHECK(failed && buzz_count(50) == 1 && wash_s(a) >= 10 && wash_s(a) < 200 && !rtc.HasAlarm(1),
              "N3 종료 쓰기 실패음 뒤 1초 재접촉 = 종료");
    }
    // N4 남의 실패음 뒤에 댄 스코프는 제 상태대로(앞 스코프의 표지를 빌리지 않는다)
    {
        sim_advance_ms(20000UL);
        const int16_t n = torn_commit_w(0x25, 25);
        fresh_w(b, 0x26, 26);
        sim_advance_ms(20000UL);
        contact(b);                                     // b 시작
        sim_advance_ms(20000UL);
        fresh_w(a, 0x25, 25);
        contact(a, n);                                  // a 시작 — 커밋은 닿고 실패음
        const bool torn = n > 0 && fail_beep() && started_w(a);
        wait_after_sound(1000);
        contact(b);
        tlog("  N4 전제=%d · b 세척 %ld초\n", torn, (long)wash_s(b));
        CHECK(torn && buzz_count(50) == 1 && wash_s(b) >= 20 && wash_s(b) < 60, "N4 다른 스코프의 실패음 뒤 1초에 댄 스코프 = 종료(번호가 같아야 재시작)");
    }
    // M1 일회성 담당자 — 실패음 뒤 재시작이 표지를 쓴다 → 다음 스코프는 담당자부터(종전엔 종료가 되어 표지가 남았다 · t_ii22 C2)
    {
        recordOption.SetManagerDisposability(true);
        sim_advance_ms(20000UL);
        touch(mgr, 2, 2);
        const int16_t n = torn_commit_w(0x27, 27);
        wait_after_sound(1000);
        contact(a);
        const bool re = n > 0 && buzz_count(50) == 1 && wash_s(a) >= 60;
        sim_advance_ms(5000UL);
        fresh_w(b, 0x28, 28);
        contact(b);
        CHECK(re && get_process(b).Rewrite == 0 && lcd_has("No Manager Info"), "M1 일회성 담당자: 실패음 뒤 재시작이 표지를 쓴다(다음 스코프 No Manager Info)");
        recordOption.SetManagerDisposability(false);
    }

    // ════ 소독기 ════
    rtc_set(rel_date(9, 0, 0));
    boot('D');
    touch(mgr);
    for (uint8_t i = 0; i < 8; ++i) sweep(true, i & 4, phase[(i >> 1) & 1], gap[i & 1]);

    // G1 동시소독 둘째의 커밋 확인이 끊긴 뒤 1.5초 → 둘째 그대로 재시작(그룹 2 · 횟수는 첫째의 +1 만)
    {
        disinfectionOption.SetSimultaneousDisinfectionSlot(2);
        disinfectionOption.SetSimultaneousDisinfectionDelay(10);
        bool found = false;
        for (int16_t n = 20; n < 45 && !found; ++n)
        {
            sim_advance_ms(60UL * 60 * 1000);
            rtc.ClearAlarm(2);
            rtc_set(rel_date(14, 0, 0));
            fresh_d(b, 0x33, 33, rel_date(14, 0, 0));
            fresh_d(a, 0x34, 34, rel_date(14, 0, 0));
            const int c0 = disinfectionOption.GetCount();
            contact(b);
            sim_advance_ms(20000UL);
            contact(a, n);
            if (a.opCount <= (uint16_t)n) break;
            if (!fail_beep() || !started_d(a)) continue;
            found = true;
            const bool pre = group_of(b) == 1 && group_of(a) == 2 && disinfectionOption.GetCount() == c0 + 1;
            wait_after_sound(1500);
            contact(a);
            tlog("  G1 자리 %d 전제=%d · 그룹 %d · 소독 %ld초 · 횟수 %d→%d\n", n, pre, group_of(a), (long)dis_s(a), c0, disinfectionOption.GetCount());
            CHECK(pre && buzz_count(50) == 1 && group_of(a) == 2 && dis_s(a) >= 60 && rtc.HasAlarm(2) &&
                      disinfectionOption.GetCount() == c0 + 1 && lcd_has("Group 2"),
                  "G1 동시소독 둘째: 실패음 뒤 1.5초 재접촉 = 둘째 그대로 재시작(그룹 2 · 횟수 그대로)");
        }
        CHECK(found, "G1 전제: 둘째의 커밋 확인 절단 자리를 찾았다");
        disinfectionOption.SetSimultaneousDisinfectionSlot(1);
    }

    done();
}
