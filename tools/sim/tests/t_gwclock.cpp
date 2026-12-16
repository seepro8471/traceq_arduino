// 2.2.43 — 게이트웨이는 검사 시작 전문의 G2(보내는 순간의 PC 시각)로 시계를 **빠르든 늦든** 맞춘다(사장님 12-16).
//  종전엔 늦을 때만 앞으로 갔다 — 올눈은 연결할 때 시각을 안 보내 빠른 게이트웨이는 빠른 채로 남았다.
//  지키는 것: PC 날짜가 출시 기준일 앞(틀린 PC)이면 뒤로 돌리지 않는다 · 앞으로는 종전처럼 · 무효·없는 G2 는 시계를 안 바꾼다(15차 A5) ·
//  태그의 검사일시는 리더기 시계가 아니라 G2.
#include "common.h"

static SimCard a;

static void fresh_scope(SimCard &t, uint8_t uid, int no)
{
    make_tag(t, uid, SCOPE_TYPE_TAG, no, "SC", "SER");
    set_process(t, Process{0, 0, 0, 0, 0, false, 0, 0});
}
static void pump(uint32_t ms)   // t_gwmix 와 같다 — 시각이 정해진 조각(serial_queue)을 차례로 읽힌다
{
    const uint32_t end = g_ms + ms;
    while (g_ms < end)
    {
        GUARDED(loop());
        if (Serial.available() > 0) GUARDED(serialEvent());
        sim_advance_ms(20);
    }
}
static void frame(const char *f)   // 세척관리·SeePro 처럼 한 번에
{
    serial_inject(f, strlen(f));
    GUARDED(serialEvent());
    run_loops(1);
}
// 보낸 시각 + 2초 안팎인가(+2초는 1.0 승계 — 전문이 다 오는 동안)
static bool near(const DateTime &now, const DateTime &sent)
{
    const int32_t d = (int32_t)(now.unixtime() - sent.unixtime());
    return d >= 2 && d <= 4;
}
static void show(const char *what, const DateTime &n)
{
    tlog("  %-28s 리더기 %04u-%02u-%02u %02u:%02u:%02u\n", what, n.year(), n.month(), n.day(), n.hour(), n.minute(), n.second());
}

int main()
{
    rtc_set(DateTime(2026, 12, 16, 8, 0, 0));
    boot('G');

    // ① 리더기 30분 빠름 → PC 시각으로 되돌린다(종전: 그대로 빠름)
    {
        rtc_set(DateTime(2026, 12, 16, 10, 30, 0));
        frame("G10000;G22026;12;16;3;10;0;0;G3KEY01;NAME01;;G4SUBJ01;;;G5;");
        const DateTime n = rtc_now_sim();
        show("① 30분 빠름 → G2 10:00", n);
        CHECK(near(n, DateTime(2026, 12, 16, 10, 0, 0)), "① 리더기가 빠르면 G2(PC 시각)로 되돌린다");
        fresh_scope(a, 0x41, 41);
        logs_clear();
        touch(a);
        CHECK(ldt_eq(get_ldt(a, SECTOR1_GATEWAY), 2026, 12, 16, 10, 0, 0), "① 태그 검사일시 = G2(리더기 시계 아님)");
    }
    // ② 리더기 2분 빠름도 — "몇 분" 차이도 맞춘다
    {
        rtc_set(DateTime(2026, 12, 16, 11, 2, 0));
        frame("G10000;G22026;12;16;3;11;0;0;G3KEY02;NAME02;;G4SUBJ02;;;G5;");
        const DateTime n = rtc_now_sim();
        show("② 2분 빠름 → G2 11:00", n);
        CHECK(near(n, DateTime(2026, 12, 16, 11, 0, 0)), "② 2분 빠른 리더기도 G2 로 맞춘다");
    }
    // ③ 리더기 늦음 → 앞으로(종전과 같음)
    {
        rtc_set(DateTime(2026, 12, 16, 11, 30, 0));
        frame("G10000;G22026;12;16;3;12;0;0;G3KEY03;NAME03;;G4SUBJ03;;;G5;");
        const DateTime n = rtc_now_sim();
        show("③ 30분 늦음 → G2 12:00", n);
        CHECK(near(n, DateTime(2026, 12, 16, 12, 0, 0)), "③ 리더기가 늦으면 앞으로(종전과 같다)");
    }
    // ④ 올눈처럼 조각으로(G1 없음 · 250ms 간격) — 같은 결과
    {
        rtc_set(DateTime(2026, 12, 16, 13, 40, 0));
        const uint32_t t0 = g_ms + 50;
        serial_queue("G22026;12;16;3;13;0;0;", 22, t0);
        serial_queue("G3KEY04;NAME04;;", 16, t0 + 250);
        serial_queue("G4SUBJ04;;;", 11, t0 + 500);
        serial_queue("G50000;00;00;M;", 15, t0 + 750);
        pump(3000);
        const DateTime n = rtc_now_sim();
        show("④ 올눈 조각 · 40분 빠름", n);
        const int32_t d = (int32_t)(n.unixtime() - DateTime(2026, 12, 16, 13, 0, 0).unixtime());
        CHECK(d >= 2 && d <= 8, "④ 올눈 조각 전문도 빠른 리더기를 G2 로 되돌린다");
        fresh_scope(a, 0x44, 44);
        logs_clear();
        touch(a);
        CHECK(memcmp(a.data[SECTOR2_PATIENT_KEY], "KEY04", 5) == 0 &&
              ldt_eq(get_ldt(a, SECTOR1_GATEWAY), 2026, 12, 16, 13, 0, 0), "④ 올눈 조각 전문의 환자·검사일시가 그대로 기록된다");
    }
    // ⑤ PC 날짜가 틀림(출시 기준일 앞) → 뒤로 돌리지 않는다
    {
        rtc_set(DateTime(2026, 12, 16, 14, 0, 0));
        frame("G10000;G22026;3;1;0;9;0;0;G3KEY05;NAME05;;G4SUBJ05;;;G5;");
        const DateTime n = rtc_now_sim();
        show("⑤ PC 3월 1일(기준일 앞)", n);
        CHECK(n.year() == 2026 && n.month() == 12 && n.day() == 16 && n.hour() == 14, "⑤ 출시 기준일 앞 PC 시각으로는 뒤로 돌리지 않는다");
    }
    // ⑥ 방전 표지 시계(2026-01-01)는 기준일 앞 PC 시각이라도 앞으로는 간다(종전과 같음)
    {
        rtc_set(DateTime(2026, 1, 1, 0, 10, 0));
        frame("G10000;G22026;5;1;5;9;0;0;G3KEY06;NAME06;;G4SUBJ06;;;G5;");
        const DateTime n = rtc_now_sim();
        show("⑥ 방전 표지 → PC 5월 1일", n);
        CHECK(near(n, DateTime(2026, 5, 1, 9, 0, 0)), "⑥ 늦은 시계는 기준일 앞 PC 시각이라도 앞으로 간다(종전과 같다)");
    }
    // ⑦ 무효 G2(2월 30일) · 빠른 리더기 → 시계를 안 바꾼다(15차 A5 그대로)
    {
        rtc_set(DateTime(2026, 12, 16, 15, 30, 0));
        frame("G10000;G22026;2;30;1;15;0;0;G3KEY07;NAME07;;G4SUBJ07;;;G5;");
        const DateTime n = rtc_now_sim();
        show("⑦ 무효 G2", n);
        CHECK(n.month() == 12 && n.day() == 16 && n.hour() == 15 && n.minute() == 30, "⑦ 무효 G2 는 시계를 안 바꾼다");
    }

    done();
    return 0;
}
