// 사장님 12-18 — 시작 성공음이 끝나고 2초 안에 같은 스코프를 다시 대면 종료가 아니라 재시작(세척기·소독기).
//  종전엔 태그에 찍힌 시작 시각(초 단위)으로만 재서, 쓰기·소리 시간만큼 창이 줄어 소리 뒤 1초 남짓에도 종료가 됐다
//  (세척 2~4초짜리 기록 · 알람 꺼짐 · 소리는 같은 성공음). 표본마다 "태그 창만으로는 종료가 될 자리(초 차이 ≥ 2)" 를 전제로 확인한다.
#include "common.h"

static SimCard mgr, a, b;

static void fresh(SimCard &t, uint8_t uid, int no, uint8_t status = 1)   // 게이트웨이를 거친 새 스코프(세척기용)
{
    char id[8], ser[8];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{status, 0, 0, 0, 0, false, 0, 0});
}
static void washed(SimCard &t, uint8_t uid, int no, const DateTime &at)   // 세척을 마친 스코프(소독기용) — 종료가 시계보다 앞이라 시계 따라가기 없음
{
    char id[8], ser[8];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{1, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, at - TimeSpan(30 * 60));
    set_record(t, SECTOR3_WASHING_END, 1, at - TimeSpan(26 * 60));
}
static int group_of(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL], sizeof(d));
    return d.GroupNumber;
}
static int32_t span_s(const SimCard &t, uint8_t from, uint8_t to)
{
    return (DefaultRtc::ToDateTime(get_ldt(t, to)) - DefaultRtc::ToDateTime(get_ldt(t, from))).totalseconds();
}

static uint32_t s_soundEnd;
// 시계를 '초 + 0.8' 위상에 두고 한 번 댔다 뗀다 — 시작이 그 초에 찍혀 소리 뒤 1초 남짓이면 태그 창(초 차이 0·1)을 벗어난다.
static void first_touch(SimCard &t, const DateTime &at)
{
    rtc_set(at);
    sim_advance_ms(800);
    logs_clear();
    buzz_clear();
    card_place(&t);
    run_loops(1);
    s_soundEnd = g_ms - 30;   // run_loops 가 loop 뒤에 더한 30ms 를 뺀다 = 처리(소리 포함)가 끝난 순간
    card_remove();
    run_loops(4);
}
// 소리 끝 + ms 에 다시 댔다 뗀다. 돌려주는 값 = 다시 대기 직전, 태그의 시작과 시계의 초 차이(판정은 그 뒤라 같거나 크다)
static int32_t retap_at(SimCard &t, uint32_t ms, uint8_t startBlock)
{
    const uint32_t passed = g_ms - s_soundEnd;
    if (ms > passed) sim_advance_ms(ms - passed);
    const int32_t gap = (rtc_now_sim() - DefaultRtc::ToDateTime(get_ldt(t, startBlock))).totalseconds();
    logs_clear();
    buzz_clear();
    card_place(&t);
    run_loops(1);
    card_remove();
    run_loops(4);
    return gap;
}
static bool no_alert() { return !lcd_has("Write Error") && !lcd_has("Read Error"); }

int main()
{
    // ════ 세척기 ════
    rtc_set(rel_date(9, 0, 0));
    boot('W');
    make_tag(mgr, 0x01, MANAGER_TYPE_TAG, 7, "ND01456", "KIMJH");
    touch(mgr);

    // W1·W2 성공음 뒤 1.5초 · 1.8초 → 재시작(시작을 새로 찍고 자동 종료 4분 · 알람 유지)
    const uint16_t retapMs[2] = {1500, 1800};
    for (uint8_t i = 0; i < 2; ++i)
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(a, 0x21 + i, 21 + i);
        first_touch(a, rel_date(9, 10 + i * 10, 0));
        const DateTime s0 = DefaultRtc::ToDateTime(get_ldt(a, SECTOR2_WASHING_START));
        const bool startedOk = get_process(a).Rewrite == 1 && rtc.HasAlarm(1);
        const int32_t gap = retap_at(a, retapMs[i], SECTOR2_WASHING_START);
        const DateTime s1 = DefaultRtc::ToDateTime(get_ldt(a, SECTOR2_WASHING_START));
        const int32_t dur = span_s(a, SECTOR2_WASHING_START, SECTOR3_WASHING_END);
        tlog("  W 성공음 뒤 %ums: 초 차이 %ld · 시작 +%ld초 · 세척시간 %ld초 · alarm=%d · 성공음 %u\n", retapMs[i], (long)gap,
             (long)(s1 - s0).totalseconds(), (long)dur, rtc.HasAlarm(1), buzz_count(50));
        CHECK(startedOk && gap >= 2, i == 0 ? "W1 전제: 첫 시작 성공 · 태그 창만으로는 종료가 될 자리(초 차이 >= 2)"
                                            : "W2 전제: 첫 시작 성공 · 태그 창만으로는 종료가 될 자리(초 차이 >= 2)");
        CHECK(get_process(a).Rewrite == 1 && dur >= 4L * 60 && dur < 5L * 60 && rtc.HasAlarm(1) &&
                  (s1 - s0).totalseconds() >= 2 && buzz_count(50) == 1 && no_alert(),
              i == 0 ? "W1 성공음 뒤 1.5초 재접촉 = 재시작(종료 아님 · 시작 새로 · 자동 종료 4분 · 알람 유지 · 성공음)"
                     : "W2 성공음 뒤 1.8초 재접촉 = 재시작");
    }
    // W3 성공음 뒤 2.3초 → 종료(창은 2초까지)
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(a, 0x23, 23);
        first_touch(a, rel_date(9, 40, 0));
        const int32_t gap = retap_at(a, 2300, SECTOR2_WASHING_START);
        const int32_t dur = span_s(a, SECTOR2_WASHING_START, SECTOR3_WASHING_END);
        tlog("  W 성공음 뒤 2300ms: 초 차이 %ld · 세척시간 %ld초 · alarm=%d\n", (long)gap, (long)dur, rtc.HasAlarm(1));
        CHECK(gap >= 2 && dur >= 2 && dur < 10 && !rtc.HasAlarm(1), "W3 성공음 뒤 2.3초 재접촉 = 종료(창은 소리 뒤 2초까지 · 알람 해제)");
    }
    // W4 "No Patient Info" 경고(1.6초) 뒤 1초 → 재시작 — 소리가 **끝난** 뒤부터 잰다(경고 시간이 창을 먹지 않는다)
    {
        recordOption.SetPatientCheck(true);
        sim_advance_ms(10UL * 60 * 1000);
        fresh(a, 0x24, 24, 0);
        first_touch(a, rel_date(9, 50, 0));
        const bool warned = lcd_has("No Patient Info") && get_process(a).Rewrite == 1;
        const int32_t gap = retap_at(a, 1000, SECTOR2_WASHING_START);
        const int32_t dur = span_s(a, SECTOR2_WASHING_START, SECTOR3_WASHING_END);
        tlog("  W 경고 뒤 1000ms: 초 차이 %ld · 세척시간 %ld초 · alarm=%d\n", (long)gap, (long)dur, rtc.HasAlarm(1));
        CHECK(warned && gap >= 2, "W4 전제: 환자정보 경고와 함께 시작 · 태그 창만으로는 종료가 될 자리");
        CHECK(dur >= 4L * 60 && dur < 5L * 60 && rtc.HasAlarm(1), "W4 경고(1.6초)가 끝나고 1초 뒤 재접촉 = 재시작");
        recordOption.SetPatientCheck(false);
    }
    // W5 성공한 **종료** 뒤 1초 재접촉은 그대로 종료(재시작으로 되살리지 않는다 — 표지는 시작에만)
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(a, 0x25, 25);
        touch(a);                                       // 시작
        sim_advance_ms(10UL * 1000);                    // 창 밖
        first_touch(a, rtc_now_sim());                  // 종료
        const bool endedOk = !rtc.HasAlarm(1);
        retap_at(a, 1000, SECTOR2_WASHING_START);
        const int32_t dur = span_s(a, SECTOR2_WASHING_START, SECTOR3_WASHING_END);
        tlog("  W 종료 뒤 1000ms: 세척시간 %ld초 · alarm=%d\n", (long)dur, rtc.HasAlarm(1));
        CHECK(endedOk && dur < 60 && !rtc.HasAlarm(1), "W5 종료 성공음 뒤 1초 재접촉은 종료 그대로(알람 없음 · 자동 종료 4분 아님)");
    }
    // W6 다른 스코프의 성공음 뒤 1초에 댄 스코프는 제 상태대로(앞 스코프의 표지를 빌리지 않는다)
    {
        sim_advance_ms(10UL * 60 * 1000);
        fresh(b, 0x26, 26);
        touch(b);                                       // b 시작
        sim_advance_ms(30UL * 1000);
        fresh(a, 0x27, 27);
        first_touch(a, rtc_now_sim());                  // a 시작
        retap_at(b, 1000, SECTOR2_WASHING_START);       // b 를 댐 → b 는 30초 전 시작 → 종료
        const int32_t dur = span_s(b, SECTOR2_WASHING_START, SECTOR3_WASHING_END);
        tlog("  W 남의 성공음 뒤 1000ms: b 세척시간 %ld초\n", (long)dur);
        CHECK(dur >= 30 && dur < 60, "W6 다른 스코프의 성공음 뒤 1초에 댄 스코프는 종료(번호가 같아야 재시작)");
    }

    // ════ 소독기 ════
    rtc_set(rel_date(10, 0, 0));
    boot('D');
    touch(mgr);

    // D1 성공음 뒤 1.5초 → 재시작(시작 새로 · 자동 종료 18분 · 알람 유지 · 횟수 한 번만)
    {
        sim_advance_ms(10UL * 60 * 1000);
        washed(a, 0x31, 31, rel_date(10, 20, 0));
        const int c0 = disinfectionOption.GetCount();
        first_touch(a, rel_date(10, 20, 0));
        const DateTime s0 = DefaultRtc::ToDateTime(get_ldt(a, SECTOR5_DISINFECTION_START));
        const bool startedOk = get_process(a).Rewrite == 2 && rtc.HasAlarm(2) && disinfectionOption.GetCount() == c0 + 1;
        const int32_t gap = retap_at(a, 1500, SECTOR5_DISINFECTION_START);
        const DateTime s1 = DefaultRtc::ToDateTime(get_ldt(a, SECTOR5_DISINFECTION_START));
        const int32_t dur = span_s(a, SECTOR5_DISINFECTION_START, SECTOR6_DISINFECTION_END);
        tlog("  D 성공음 뒤 1500ms: 초 차이 %ld · 시작 +%ld초 · 소독시간 %ld초 · alarm=%d · 횟수 %d→%d\n", (long)gap,
             (long)(s1 - s0).totalseconds(), (long)dur, rtc.HasAlarm(2), c0, disinfectionOption.GetCount());
        CHECK(startedOk && gap >= 2, "D1 전제: 첫 시작 성공(횟수 +1) · 태그 창만으로는 종료가 될 자리(초 차이 >= 2)");
        CHECK(get_process(a).Rewrite == 2 && dur >= 18L * 60 && dur < 19L * 60 && rtc.HasAlarm(2) &&
                  (s1 - s0).totalseconds() >= 2 && disinfectionOption.GetCount() == c0 + 1 && no_alert(),
              "D1 성공음 뒤 1.5초 재접촉 = 재시작(종료 아님 · 자동 종료 18분 · 알람 유지 · 횟수 그대로)");
    }
    // D2 성공음 뒤 2.3초 → 종료
    {
        sim_advance_ms(30UL * 60 * 1000);
        washed(a, 0x32, 32, rel_date(11, 0, 0));
        const int c0 = disinfectionOption.GetCount();
        first_touch(a, rel_date(11, 0, 0));
        const int32_t gap = retap_at(a, 2300, SECTOR5_DISINFECTION_START);
        const int32_t dur = span_s(a, SECTOR5_DISINFECTION_START, SECTOR6_DISINFECTION_END);
        tlog("  D 성공음 뒤 2300ms: 초 차이 %ld · 소독시간 %ld초 · alarm=%d\n", (long)gap, (long)dur, rtc.HasAlarm(2));
        CHECK(gap >= 2 && dur >= 2 && dur < 10 && !rtc.HasAlarm(2) && disinfectionOption.GetCount() == c0 + 1,
              "D2 성공음 뒤 2.3초 재접촉 = 종료(알람 해제 · 횟수는 시작의 +1 그대로)");
    }
    // D3 동시소독 둘째가 성공음 뒤 1.5초에 다시 대면 둘째 그대로 재시작(그룹 2 · 횟수 그대로)
    {
        disinfectionOption.SetSimultaneousDisinfectionSlot(2);
        disinfectionOption.SetSimultaneousDisinfectionDelay(10);
        sim_advance_ms(30UL * 60 * 1000);
        washed(b, 0x33, 33, rel_date(12, 0, 0));
        washed(a, 0x34, 34, rel_date(12, 0, 0));
        rtc_set(rel_date(12, 0, 0));
        const int c0 = disinfectionOption.GetCount();
        touch(b);                                       // 첫째(그룹 1)
        sim_advance_ms(20UL * 1000);
        first_touch(a, rtc_now_sim());                  // 둘째(그룹 2)
        const bool second = group_of(a) == 2 && disinfectionOption.GetCount() == c0 + 1;
        const int32_t gap = retap_at(a, 1500, SECTOR5_DISINFECTION_START);
        const int32_t dur = span_s(a, SECTOR5_DISINFECTION_START, SECTOR6_DISINFECTION_END);
        tlog("  D 둘째 성공음 뒤 1500ms: 초 차이 %ld · 그룹 %d · 소독시간 %ld초 · 횟수 %d→%d · lcd=[%s]\n", (long)gap, group_of(a),
             (long)dur, c0, disinfectionOption.GetCount(), lcd_row(2));
        CHECK(second && gap >= 2, "D3 전제: 둘째로 시작(그룹 2 · 횟수는 첫째의 +1 만) · 태그 창만으로는 종료가 될 자리");
        CHECK(group_of(a) == 2 && dur >= 18L * 60 && dur < 19L * 60 && disinfectionOption.GetCount() == c0 + 1 &&
                  lcd_has("Group 2"),
              "D3 둘째의 성공음 뒤 1.5초 재접촉 = 둘째 그대로 재시작(그룹 2 · 횟수 그대로 · 화면 Group 2)");
        disinfectionOption.SetSimultaneousDisinfectionSlot(1);
    }

    done();
}
