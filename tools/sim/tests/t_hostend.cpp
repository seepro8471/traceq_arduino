// 동시소독: 첫 스코프(host)를 한 번 더 대 종료가 돼도 창 안·소독 시간 전이면 창을 남긴다(2.2.39 · 사장님 12-15).
//  병원 자료: 같이 넣은 둘째가 그룹 1 로 남아 한 배치가 2회로 세어졌다 — 첫 스코프를 곧바로 한 번 더 댄 것이 창을 닫았다.
#include "common.h"

static SimCard a, b, c, clr;
static unsigned char mk[ManagerOption::KEY_SIZE]  = {'M', 'G', 'R', 'E'};
static unsigned char mn[ManagerOption::NAME_SIZE] = {'L', 'E', 'E'};

static void dev_d(uint8_t delay)
{
    power_restore();
    deviceOption.SetType('D');
    hard_reset(false, 2);
    deviceOption.SetNumber(2);
    managerOption.SetData(mk, mn);
    recordOption.SetManagerDisposability(false);
    recordOption.SetPatientCheck(false);
    disinfectionOption.SetSimultaneousDisinfectionSlot(2);
    disinfectionOption.SetSimultaneousDisinfectionDelay(delay);
    disinfectionOption.SetMaximumCount(0);
    disinfectionOption.SetCount(0);
    alarmOption.SetTimeSlot2(18);
    make_tag(clr, 0x0A, CLEAR_TYPE_TAG, 0, "CLR", "CLR");
}
static void washed(SimCard &t, uint8_t uid, int no)   // 세척까지 마친 스코프
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{1, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, rel_date(9, 0, 0));
    set_record(t, SECTOR3_WASHING_END, 1, rel_date(9, 4, 0));
}
static int grp(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL], sizeof(d));
    return d.GroupNumber;
}
static int32_t run_s(const SimCard &t)   // 태그의 소독 시작→종료(초)
{
    return (DefaultRtc::ToDateTime(get_ldt(t, SECTOR6_DISINFECTION_END)) -
            DefaultRtc::ToDateTime(get_ldt(t, SECTOR5_DISINFECTION_START))).totalseconds();
}
// 시계를 그 시각으로 — 앞으로 가면 실제 시간도 그만큼(최대 5초) 흐른다(시계만 건너뛰면 '성공음 뒤 2초'(12-18 RAM 표지) 안으로 읽힌다)
static void at(int h, int m, int s)
{
    const DateTime t = rel_date(h, m, s);
    const int32_t d = (t - rtc_now_sim()).totalseconds();
    if (d > 0) sim_advance_ms((uint32_t)(d > 5 ? 5 : d) * 1000UL);
    rtc_set(t);
}

int main()
{
    at(8, 0, 0);
    boot('D');

    // ── E1 요청 그대로: 첫 스코프를 40초 뒤 한 번 더 댐(종료) → 1분 30초에 넣은 둘째는 그룹 2 ──
    dev_d(3);
    washed(a, 0x11, 11); washed(b, 0x12, 12);
    at(10, 0, 0);  touch(a);
    at(10, 0, 40); logs_clear(); buzz_clear(); touch(a);
    const bool endOk = get_process(a).Rewrite == 2 && run_s(a) == 40 && buzz_count(50) == 1 && !rtc.HasAlarm(2);
    at(10, 1, 30); logs_clear(); touch(b);
    tlog("  E1 종료 %ld초 · 둘째 그룹=%d · 횟수=%d\n", (long)run_s(a), grp(b), disinfectionOption.GetCount());
    CHECK(endOk, "E1 첫 스코프의 이른 종료는 지금처럼 기록된다(종료 시각 · 성공음 · 알람 해제)");
    CHECK(grp(b) == 2 && disinfectionOption.GetCount() == 1, "E1 그 뒤 창 안의 둘째는 그룹 2 · 횟수 그대로(1)");
    CHECK(lcd_has("Group 2"), "E1 둘째 화면 Group 2");

    // ── E2 창(3분)이 지난 뒤 넣은 둘째는 지금처럼 그룹 1 ──
    dev_d(3);
    washed(a, 0x21, 21); washed(b, 0x22, 22);
    at(11, 0, 0);  touch(a);
    at(11, 0, 40); touch(a);
    at(11, 3, 30); touch(b);
    CHECK(grp(b) == 1 && disinfectionOption.GetCount() == 2, "E2 창이 지난 뒤 둘째는 그룹 1 · 횟수 2");

    // ── E3 둘째가 이미 들어와 창이 닫힌 뒤의 이른 종료 → 셋째는 지금처럼 새 그룹 1 ──
    dev_d(3);
    washed(a, 0x31, 31); washed(b, 0x32, 32); washed(c, 0x33, 33);
    at(12, 0, 0);  touch(a);
    at(12, 0, 20); touch(b);
    at(12, 0, 40); touch(a);
    at(12, 1, 0);  touch(c);
    CHECK(grp(b) == 2 && grp(c) == 1 && disinfectionOption.GetCount() == 2, "E3 둘째 2 · 셋째 1 · 횟수 2(지금과 같음)");

    // ── E4 이른 종료 뒤 같은 스코프를 다시 세척해 창 안에서 시작 → 그 스코프는 새 그룹 1(그룹 2 가 되면 대장에 0001 없는 0002) ──
    dev_d(3);
    washed(a, 0x41, 41); washed(b, 0x42, 42);
    at(13, 0, 0);  touch(a);
    at(13, 0, 40); touch(a);
    washed(a, 0x41, 41);
    at(13, 1, 30); touch(a);
    const int ga = grp(a), na = disinfectionOption.GetCount();
    at(13, 2, 0);  touch(b);
    tlog("  E4 다시 시작한 a 그룹=%d 횟수=%d · 뒤의 b 그룹=%d 횟수=%d\n", ga, na, grp(b), disinfectionOption.GetCount());
    CHECK(ga == 1 && na == 2, "E4 같은 스코프의 새 시작은 그룹 1 · 횟수 +1");
    CHECK(grp(b) == 2 && disinfectionOption.GetCount() == 2, "E4 그 창 안의 둘째는 그룹 2");

    // ── E5 딜레이를 소독 시간(18분)보다 길게(30분) 둔 기기 ──
    dev_d(30);
    washed(a, 0x51, 51); washed(b, 0x52, 52);
    at(14, 0, 0);  touch(a);
    at(14, 19, 0); touch(a);                                   // 정상 종료(소독 시간 뒤 · 창 안)
    at(14, 21, 0); touch(b);                                   // 다음 배치
    CHECK(grp(b) == 1 && disinfectionOption.GetCount() == 2, "E5 정상 종료는 창을 닫는다 — 다음 배치 첫 스코프는 그룹 1 · 횟수 2(모자라지 않음)");
    washed(a, 0x53, 53); washed(b, 0x54, 54);
    at(15, 0, 0);  touch(a);
    at(15, 10, 0); touch(a);                                   // 소독 시간 전 종료
    at(15, 12, 0); touch(b);
    CHECK(grp(b) == 2 && disinfectionOption.GetCount() == 3, "E5 소독 시간 전 종료는 창을 남긴다 — 창 안 둘째 그룹 2");

    // ── E6 액교환 뒤 이동(빼기)은 지금처럼 창을 닫는다 ──
    dev_d(3);
    washed(a, 0x61, 61); washed(b, 0x62, 62);
    at(16, 0, 0);  touch(a);
    at(16, 0, 30); touch(clr);
    sim_advance_ms(3000);
    logs_clear(); touch(a);
    const bool movedA = get_process(a).MovementNeeded && get_process(a).Rewrite == 0;
    const int c6 = disinfectionOption.GetCount();
    at(16, 1, 30); touch(b);
    CHECK(movedA && grp(b) == 1 && disinfectionOption.GetCount() == c6 + 1, "E6 이동 뒤 창 안 스코프는 그룹 1 · 횟수 +1(지금과 같음)");

    // ── E7 첫 스코프를 세 번 댐(시작 · 종료 · 종료) → 둘째는 여전히 그룹 2 ──
    dev_d(3);
    washed(a, 0x71, 71); washed(b, 0x72, 72);
    at(17, 0, 0);  touch(a);
    at(17, 0, 30); touch(a);
    at(17, 0, 50); touch(a);
    at(17, 1, 20); touch(b);
    CHECK(run_s(a) == 50 && grp(b) == 2 && disinfectionOption.GetCount() == 1, "E7 세 번째 접촉도 종료 · 둘째 그룹 2 · 횟수 1");

    // ── E8 2초 재시작 규칙은 그대로 — 1초 뒤 다시 대면 재시작(종료 아님) ──
    dev_d(3);
    washed(a, 0x81, 81); washed(b, 0x82, 82);
    at(18, 0, 0);  touch(a);
    at(18, 0, 1);  touch(a);
    at(18, 0, 30); touch(b);
    CHECK(run_s(a) >= 18 * 60 && grp(b) == 2 && disinfectionOption.GetCount() == 1, "E8 재시작은 종료를 미리 채운 그대로 · 둘째 그룹 2");

    done();
}
