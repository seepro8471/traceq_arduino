// 소독기 시계 따라가기(2.2.39 · 사장님 12-15): 시계가 기준일보다 앞(방전)이거나, 시계가 맞아도 세척 시작이
//  소독기 시각보다 5분 이상 늦으면 "세척 종료 + 1분" 으로 맞춘다. 5분 미만은 그대로.
#include "common.h"

static SimCard a, b;
static unsigned char mk[ManagerOption::KEY_SIZE]  = {'M', 'G', 'R', 'K'};
static unsigned char mn[ManagerOption::NAME_SIZE] = {'P', 'A', 'R', 'K'};

static void dev_d()
{
    power_restore();
    deviceOption.SetType('D');
    hard_reset(false, 2);
    deviceOption.SetNumber(2);
    managerOption.SetData(mk, mn);
    recordOption.SetManagerDisposability(false);
    recordOption.SetPatientCheck(false);
    disinfectionOption.SetSimultaneousDisinfectionSlot(2);
    disinfectionOption.SetSimultaneousDisinfectionDelay(3);
    disinfectionOption.SetMaximumCount(0);
    disinfectionOption.SetCount(0);
    alarmOption.SetTimeSlot1(3);
    alarmOption.SetTimeSlot2(18);
}
// 세척 시작 ws · 세척 종료 we(없으면 0)
static void washed(SimCard &t, uint8_t uid, int no, const DateTime &ws, const DateTime *we)
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{1, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, ws);
    if (we) set_record(t, SECTOR3_WASHING_END, 1, *we);
    else    memset(t.data[SECTOR3_WASHING_END], 0, 10);
}
static DateTime plus(const DateTime &t, int32_t s) { return DateTime(t.unixtime() + s); }
static int32_t diff_s(const DateTime &x, const DateTime &y) { return (int32_t)(x.unixtime() - y.unixtime()); }
static DateTime start_of(const SimCard &t) { return DefaultRtc::ToDateTime(get_ldt(t, SECTOR5_DISINFECTION_START)); }
static int grp(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL], sizeof(d));
    return d.GroupNumber;
}

int main()
{
    const DateTime T0 = rel_date(10, 0, 0);
    rtc_set(T0);
    boot('D');

    // ── K1 시계 맞음 · 세척 시작이 4분 59초 늦음 → 그대로 ──
    dev_d();
    { const DateTime ws = plus(T0, 299), we = plus(ws, 180); washed(a, 0x11, 11, ws, &we); }
    rtc_set(T0); touch(a);
    tlog("  K1 소독 시작 - T0 = %ld초\n", (long)diff_s(start_of(a), T0));
    CHECK(diff_s(start_of(a), T0) == 0 && diff_s(rtc.GetCurrentDateTime(), T0) < 60, "K1 5분 미만(4:59)은 시계·시작 시각 그대로");

    // ── K2 시계 맞음 · 정확히 5분 늦음 → 세척 종료 + 1분 ──
    dev_d();
    const DateTime ws2 = plus(T0, 300), we2 = plus(ws2, 180);
    washed(a, 0x12, 12, ws2, &we2);
    rtc_set(T0); touch(a);
    tlog("  K2 소독 시작 - 세척 종료 = %ld초\n", (long)diff_s(start_of(a), we2));
    CHECK(diff_s(start_of(a), we2) == 60 && diff_s(rtc.GetCurrentDateTime(), we2) >= 60 && diff_s(rtc.GetCurrentDateTime(), we2) < 120,
          "K2 5분(경계)이면 시계·시작 = 세척 종료 + 1분");
    const int32_t rem = rtc.GetAlarmRemainingSeconds(2);
    tlog("  K2 알람 남은 시간 %ld초\n", (long)rem);
    CHECK(rem > 17 * 60 && rem <= 18 * 60, "K2 알람은 맞춘 시계 기준 18분(먼저 울리지 않는다)");

    // ── K3 시계 맞음 · 30분 늦음 · 세척 종료 기록 없음 → 세척 시작 + 세척 시간(3분) + 1분 ──
    dev_d();
    const DateTime ws3 = plus(T0, 1800);
    washed(a, 0x13, 13, ws3, nullptr);
    rtc_set(T0); touch(a);
    CHECK(diff_s(start_of(a), ws3) == 4 * 60, "K3 종료 기록이 없으면 세척 시작 + 세척 시간 + 1분");

    // ── K4 방전(기준일보다 앞) · 세척 시작이 1분만 늦어도 → 지금처럼 따라간다 ──
    dev_d();
    const DateTime dead(2026, 1, 1, 0, 0, 30);
    const DateTime ws4 = plus(dead, 60), we4 = plus(ws4, 180);
    washed(a, 0x14, 14, ws4, &we4);
    rtc_set(dead); touch(a);
    CHECK(diff_s(start_of(a), we4) == 60, "K4 방전 소독기는 늦은 정도와 상관없이 세척 종료 + 1분(지금과 같음)");

    // ── K5 시계 맞음 · 세척 시작이 앞(정상) → 그대로 ──
    dev_d();
    { const DateTime ws = plus(T0, -600), we = plus(ws, 180); washed(a, 0x15, 15, ws, &we); }
    rtc_set(T0); touch(a);
    CHECK(diff_s(start_of(a), T0) == 0, "K5 정상(세척이 앞)은 그대로");

    // ── K6 묶음: 첫 스코프가 정상 · 둘째가 10분 앞선 세척기 → 둘째는 그룹 2(시계를 맞추기 전에 정한다) ──
    dev_d();
    { const DateTime ws = plus(T0, -600), we = plus(ws, 180); washed(a, 0x16, 16, ws, &we); }
    { const DateTime ws = plus(T0, 600),  we = plus(ws, 180); washed(b, 0x17, 17, ws, &we); }
    rtc_set(T0); touch(a);
    rtc_set(plus(T0, 30)); touch(b);
    tlog("  K6 a 그룹=%d b 그룹=%d 횟수=%d 시계-T0=%ld초\n", grp(a), grp(b), disinfectionOption.GetCount(), (long)diff_s(rtc.GetCurrentDateTime(), T0));
    CHECK(grp(a) == 1 && grp(b) == 2 && disinfectionOption.GetCount() == 1, "K6 둘째가 시계를 맞춰도 그룹 2 · 횟수 1");
    CHECK(diff_s(rtc.GetCurrentDateTime(), T0) >= 14 * 60, "K6 시계는 둘째의 세척 종료 + 1분으로 맞춰졌다(양성대조)");

    // ── K7 묶음: 첫 스코프가 10분 앞선 세척기(시계 맞춤) · 30초 뒤 둘째 정상 → 둘째는 그룹 2(창도 맞춘 시계 기준) ──
    dev_d();
    const DateTime ws7 = plus(T0, 600), we7 = plus(ws7, 180);
    washed(a, 0x18, 18, ws7, &we7);
    { const DateTime ws = plus(T0, -600), we = plus(ws, 180); washed(b, 0x19, 19, ws, &we); }
    rtc_set(T0); touch(a);
    const DateTime after = rtc.GetCurrentDateTime();
    rtc_set(plus(after, 30)); touch(b);
    CHECK(diff_s(start_of(a), we7) == 60 && grp(b) == 2 && disinfectionOption.GetCount() == 1, "K7 첫 스코프가 시계를 맞춰도 둘째는 그룹 2 · 횟수 1");

    done();
}
