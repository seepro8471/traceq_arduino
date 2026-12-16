// 14회차 II-C P2-3 잠금 — 동시소독 guest 의 커밋은 됐는데 확인 읽기가 끊겨 Write Error 가 난 뒤 사람이 다시 댄다.
//  옛 결함: 재시작이 RAM 슬롯(이 스코프를 모른다)만 보고 커밋된 그룹2 를 1 로 덮어 host·창이 A 에서 B 로 옮겨갔다.
//  S3  재시작 창(2초 · 10-09) 안 재접촉(재시작) — 태그 DETAIL 의 그룹2 를 지키고(횟수 불변), 그 뒤 C 는 대조와 같이 새 host.
//  S3b 창 밖(12초) 재접촉 — 종료로 기록된다(대조 · 8차 판정) · S3c 실패음 뒤 3초 재접촉도 창 밖 = 종료(창이 10초이던 15차엔 재시작).
//  S4  S3 을 이동해 온 스코프(2차 · DETAIL2)로 — 재시작이 DETAIL2 를 읽어야 한다(15차 III-H d1).
//  S5~S7 (사장님 12-16) 재시작 때 그룹 칸 읽기만 실패 — 태그의 시작 시각으로 첫 시도와 같은 그룹(종전: RAM → 그룹2 를 1 로 덮음).
#include "common.h"

static SimCard a, b, c;
static unsigned char mk[ManagerOption::KEY_SIZE]  = {'M', 'G', 'R', '1'};
static unsigned char mn[ManagerOption::NAME_SIZE] = {'K', 'I', 'M'};

static int group_of(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL], sizeof(d));
    return d.GroupNumber;
}
static void washed(SimCard &t, uint8_t uid, int no)
{
    char id[10], ser[10];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{1, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, rel_date(9, 0, 0));
    set_record(t, SECTOR3_WASHING_END, 1, rel_date(9, 4, 0));
}
static int group2_of(const SimCard &t)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[SECTOR14_DISINFECTION_DETAIL2], sizeof(d));
    return d.GroupNumber;
}
// 기기1 에서 1차를 마치고 **이동 처리된**(MV=1 · RW=0) 스코프 — 다음 접촉이 2차 시작
static void moved(SimCard &t, uint8_t uid, int no)
{
    washed(t, uid, no);
    set_process(t, Process{1, 1, 1, 1, 1, true, 0, 0});
    set_record(t, SECTOR5_DISINFECTION_START, 1, rel_date(9, 10, 0));
    set_record(t, SECTOR6_DISINFECTION_END, 1, rel_date(9, 30, 0));
    DisinfectionDetail d{};
    d.GroupNumber = 1;
    put_block(t, SECTOR14_DISINFECTION_DETAIL, &d, sizeof(d));
}
static void as_disinfector()
{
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
}
static void secs(const char *tag, const SimCard &t)
{
    const LocalDateTime s = get_ldt(t, SECTOR5_DISINFECTION_START);
    tlog("  %s start=%02u:%02u:%02u grp=%d RW=%u\n", tag, s.Time.Hour, s.Time.Minute, s.Time.Second,
         group_of(t), get_process(t).Rewrite);
}

int main()
{
    rtc_set(rel_date(10, 0, 0));
    boot('D');

    // ---- control: no failure ----
    int ctlCountC = -1, ctlGrpC = -1, ctlGrpB = -1;
    {
        as_disinfector();
        rtc_set(rel_date(10, 0, 0));
        washed(a, 0x21, 21); touch(a);                       // A host 10:00:00
        rtc_set(rel_date(10, 2, 30));
        washed(b, 0x22, 22); touch(b);                       // B guest (window 10:00..10:03)
        const int c0 = disinfectionOption.GetCount();
        rtc_set(rel_date(10, 4, 0));
        washed(c, 0x23, 23); touch(c);                       // C outside A's window -> new host
        ctlGrpB = group_of(b); ctlGrpC = group_of(c); ctlCountC = disinfectionOption.GetCount() - c0;
        tlog("  CTL: grpA=%d grpB=%d grpC=%d count(C)+%d total=%d\n", group_of(a), ctlGrpB, ctlGrpC, ctlCountC,
             disinfectionOption.GetCount());
        CHECK(ctlGrpB == 2 && ctlGrpC == 1 && ctlCountC == 1, "대조: B 는 guest(그룹2) · C 는 새 host(그룹1) · 횟수 +1");
    }

    // ---- S3: B commit lands, confirm fails -> Write Error -> re-touch inside the 2 s restart window ----
    {
        as_disinfector();
        rtc_set(rel_date(10, 0, 0));
        washed(a, 0x31, 31); touch(a);                       // A host
        rtc_set(rel_date(10, 2, 30));
        washed(b, 0x32, 32);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        logs_clear(); touch(b, 1, 4);
        b.readErrBlock = -1; b.readErrTimes = 0; b.readErrSkip = 0;
        const int grpFirst = group_of(b);
        secs("S3 B torn", b);
        tlog("  S3 B torn: WriteError=%d fail100=%u count=%d\n", lcd_has("Write Error"), buzz_count(100),
             disinfectionOption.GetCount());
        CHECK(lcd_has("Write Error") && get_process(b).Rewrite == 2 && grpFirst == 2,
              "S3 전제: B 는 그룹2 로 커밋됐는데 기기는 Write Error 를 냈다");
        const uint32_t g0 = g_ms;
        const int cTorn = disinfectionOption.GetCount();    // guest 커밋(확인 실패)까지의 횟수 — 재시작이 이것을 올리면 안 된다
        logs_clear(); touch(b, 1, 4);                       // re-touch right after the failure sound
        tlog("  S3 re-touch after %lu ms: ok50=%u count %d->%d\n", (unsigned long)(g_ms - g0), buzz_count(50), cTorn,
             disinfectionOption.GetCount());
        secs("S3 B restart", b);
        const int grpAfter = group_of(b);
        CHECK(grpAfter == 2, "S3 창(2초) 안 재접촉이 커밋된 그룹2 를 지킨다(RAM 이 모르면 태그의 DETAIL 을 믿는다)");
        CHECK(disinfectionOption.GetCount() == cTorn,
              "S3(17차) guest 의 찢긴 커밋 뒤 재시작은 횟수를 올리지 않는다(16차 횟수 보정의 `!isGuest` 항 · 배치 1회)");
        const int c0 = disinfectionOption.GetCount();
        rtc_set(rel_date(10, 4, 0));
        washed(c, 0x33, 33); touch(c);                       // outside A's window, inside B's new one
        tlog("  S3: grpA=%d grpB=%d grpC=%d count(C)+%d total=%d\n", group_of(a), grpAfter, group_of(c),
             disinfectionOption.GetCount() - c0, disinfectionOption.GetCount());
        CHECK(group_of(c) == ctlGrpC && disinfectionOption.GetCount() - c0 == ctlCountC,
              "S3 그 뒤 C 는 대조와 같이 새 host(그룹1)·횟수 +1 — host·창이 B 로 옮겨지지 않는다");
    }

    // ---- S3b: same, but the re-touch is outside the window (end path) - for comparison ----
    {
        as_disinfector();
        rtc_set(rel_date(12, 0, 0));
        washed(a, 0x41, 41); touch(a);
        rtc_set(rel_date(12, 2, 30));
        washed(b, 0x42, 42);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        touch(b, 1, 4);
        b.readErrBlock = -1; b.readErrTimes = 0; b.readErrSkip = 0;
        // 사장님 10-09: 재시작 창 2초(15차 A3 의 10초를 되돌림). 실패음(0.8초) 뒤 3초 재접촉은 창 밖 = **종료**(종료 시각이 재접촉 시각 12:02 로
        //  덮여 짧은 소독이 완료로 남는다 — 알려진 대가 · 사장님 감수). 창 안(0.3초)이면 재시작.
        sim_advance_ms(3000);
        logs_clear(); touch(b);
        const LocalDateTime s3 = get_ldt(b, SECTOR5_DISINFECTION_START);
        const LocalDateTime e3 = get_ldt(b, SECTOR6_DISINFECTION_END);
        tlog("  S3c (3s): grpB=%d RW=%u start=%02u:%02u:%02u end=%02u:%02u:%02u\n", group_of(b), get_process(b).Rewrite,
             s3.Time.Hour, s3.Time.Minute, s3.Time.Second, e3.Time.Hour, e3.Time.Minute, e3.Time.Second);
        CHECK(group_of(b) == 2 && get_process(b).Rewrite == 2 && e3.Time.Hour == 12 && e3.Time.Minute == 2,
              "S3c(10-09 창 2초) 실패음 뒤 3초 재접촉은 창 밖 → 종료(종료 시각 = 재접촉 시각 · 창이 10초면 재시작이 되어 빨강)");
        // 창 밖 재접촉 = 종료 — 종료로 기록됐다는 증거는 블록 종료 시각이 미리채움이 아니라 재접촉 시각(12:02)
        sim_advance_ms(12000);
        logs_clear(); touch(b);
        const LocalDateTime s = get_ldt(b, SECTOR5_DISINFECTION_START);
        const LocalDateTime e = get_ldt(b, SECTOR6_DISINFECTION_END);
        tlog("  S3b (>10s): grpB=%d start=%02u:%02u:%02u end=%02u:%02u:%02u\n", group_of(b),
             s.Time.Hour, s.Time.Minute, s.Time.Second, e.Time.Hour, e.Time.Minute, e.Time.Second);
        CHECK(group_of(b) == 2 && e.Time.Hour == 12 && e.Time.Minute == 2 && e.Time.Second >= 40,
              "S3b 사실: 창 밖 재접촉은 종료로 기록된다(종료 시각 = 재접촉 시각 · 그룹2 그대로 · 8차 판정)");
    }

    // ---- S4: 같은 것을 **이동해 온 스코프(2차)** 로 — 재시작이 DETAIL2 를 읽어야 한다 ----
    //  15차 III-H d1: DETAIL(1차 · 그룹1)을 읽게 되돌려도 초록이었다(S3 는 1차만) → 그러면 2차 그룹2 가 1 로 덮이고 host 가 옮겨간다.
    {
        as_disinfector();
        rtc_set(rel_date(13, 0, 0));
        moved(a, 0x51, 51); touch(a);                       // A 2차 host 13:00
        rtc_set(rel_date(13, 2, 30));
        moved(b, 0x52, 52);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        touch(b, 1, 4);                                     // 2차 guest 커밋은 됐는데 확인 읽기 실패 → Write Error
        b.readErrBlock = -1; b.readErrTimes = 0; b.readErrSkip = 0;
        const int grpBefore = group2_of(b);
        logs_clear(); touch(b);                             // 2초 안 재접촉 = 재시작(RAM 은 b 를 모른다)
        const int grpAfter = group2_of(b);
        rtc_set(rel_date(13, 4, 0));
        const int c0 = disinfectionOption.GetCount();
        moved(c, 0x53, 53); touch(c);                       // 창 밖 → 새 host
        tlog("  S4 이동 스코프: grpB %d→%d grpA=%d grpC=%d count(C)+%d\n", grpBefore, grpAfter, group2_of(a), group2_of(c),
             disinfectionOption.GetCount() - c0);
        CHECK(grpBefore == 2 && grpAfter == 2,
              "S4 이동해 온 스코프의 2초 안 재접촉도 커밋된 2차 그룹2(DETAIL2)를 지킨다(1차 DETAIL 을 읽으면 1 로 덮인다)");
        CHECK(group2_of(a) == 1 && group2_of(c) == 1 && disinfectionOption.GetCount() - c0 == 1,
              "S4 그 뒤 C 는 새 host(그룹1)·횟수 +1 — host·창이 B 로 옮겨지지 않는다");
    }

    // ---- S5: S3 + 재시작의 그룹 칸(DETAIL) 읽기가 실패(읽기 한 번 = 시도 3번 전부) ----
    {
        as_disinfector();
        rtc_set(rel_date(14, 0, 0));
        washed(a, 0x61, 61); touch(a);                       // A host
        rtc_set(rel_date(14, 2, 30));
        washed(b, 0x62, 62);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        touch(b, 1, 4);                                     // guest 커밋은 됐는데 확인 읽기 실패 → Write Error
        b.readErrBlock = SECTOR14_DISINFECTION_DETAIL; b.readErrSkip = 0; b.readErrTimes = 3;
        const int cTorn = disinfectionOption.GetCount();
        logs_clear(); touch(b, 1, 4);                       // 2초 안 재접촉 = 재시작
        const int leftErr = b.readErrTimes;
        b.readErrBlock = -1; b.readErrTimes = 0;
        const bool alert = lcd_has("Read Error") || lcd_has("Write Error");
        const int grpAfter = group_of(b), cAfter = disinfectionOption.GetCount();
        rtc_set(rel_date(14, 4, 0));
        const int c0 = disinfectionOption.GetCount();
        washed(c, 0x63, 63); touch(c);                      // A 의 창 밖
        tlog("  S5 그룹 칸 읽기 실패: 남은 주입=%d 알림=%d grpB=%d 횟수 %d→%d grpC=%d count(C)+%d\n", leftErr, alert, grpAfter,
             cTorn, cAfter, group_of(c), disinfectionOption.GetCount() - c0);
        CHECK(leftErr == 0 && !alert, "S5 전제: 재시작이 그룹 칸을 읽으려다 3번 다 실패했고, 그 뒤 쓰기는 정상(성공음)");
        CHECK(grpAfter == 2 && cAfter == cTorn,
              "S5 그룹 칸을 못 읽어도 시작 시각이 A 의 창 안이라 그룹2 그대로 · 횟수 불변(종전: 1 로 덮이고 +1)");
        CHECK(group_of(c) == 1 && disinfectionOption.GetCount() - c0 == 1,
              "S5 그 뒤 C 는 새 host(그룹1)·횟수 +1 — B 에 묶이지 않는다");
    }

    // ---- S6: host(첫 스코프)의 찢긴 커밋 + 그룹 칸 읽기 실패 — 창 밖이라 그룹1 · 16차 횟수 보정 +1 ----
    {
        as_disinfector();
        rtc_set(rel_date(15, 0, 0));
        washed(a, 0x71, 71);
        a.readErrBlock = SECTOR1_PROCESS; a.readErrSkip = 1; a.readErrTimes = 30;
        const int c0 = disinfectionOption.GetCount();
        touch(a, 1, 4);                                     // host 커밋은 됐는데 확인 읽기 실패
        a.readErrBlock = SECTOR14_DISINFECTION_DETAIL; a.readErrSkip = 0; a.readErrTimes = 3;
        logs_clear(); touch(a, 1, 4);
        const int leftErr = a.readErrTimes;
        a.readErrBlock = -1; a.readErrTimes = 0;
        const int grpA = group_of(a), cA = disinfectionOption.GetCount() - c0;
        rtc_set(rel_date(15, 2, 30));
        washed(b, 0x72, 72); touch(b);                      // A 의 창 안 → guest
        tlog("  S6 host 찢김: 남은 주입=%d grpA=%d count(A)+%d grpB=%d total+%d\n", leftErr, grpA, cA, group_of(b),
             disinfectionOption.GetCount() - c0);
        CHECK(leftErr == 0 && grpA == 1 && cA == 1,
              "S6 host 의 재시작은 그룹 칸을 못 읽어도 그룹1 · 횟수 +1(16차 보정)");
        CHECK(group_of(b) == 2 && disinfectionOption.GetCount() - c0 == 1,
              "S6 그 뒤 B 는 A 의 창 안이라 둘째(그룹2) · 횟수 그대로");
    }

    // ---- S7: S4(이동해 온 스코프 · DETAIL2) + 그룹 칸 읽기 실패 ----
    {
        as_disinfector();
        rtc_set(rel_date(16, 0, 0));
        moved(a, 0x81, 81); touch(a);                       // A 2차 host
        rtc_set(rel_date(16, 2, 30));
        moved(b, 0x82, 82);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        touch(b, 1, 4);
        b.readErrBlock = SECTOR14_DISINFECTION_DETAIL2; b.readErrSkip = 0; b.readErrTimes = 3;
        logs_clear(); touch(b);
        const int leftErr = b.readErrTimes;
        b.readErrBlock = -1; b.readErrTimes = 0;
        const int grpAfter = group2_of(b);
        rtc_set(rel_date(16, 4, 0));
        const int c0 = disinfectionOption.GetCount();
        moved(c, 0x83, 83); touch(c);
        tlog("  S7 이동 스코프 그룹 칸 읽기 실패: 남은 주입=%d grpB=%d grpC=%d count(C)+%d\n", leftErr, grpAfter, group2_of(c),
             disinfectionOption.GetCount() - c0);
        CHECK(leftErr == 0 && grpAfter == 2,
              "S7 이동해 온 스코프도 그룹 칸(DETAIL2)을 못 읽으면 시작 시각으로 — 2차 그룹2 그대로");
        CHECK(group2_of(c) == 1 && disinfectionOption.GetCount() - c0 == 1,
              "S7 그 뒤 C 는 새 host(그룹1)·횟수 +1");
    }

    // ---- S8: 창 끝 마지막 초(A + 3분)에 댄 B — 재시작은 창을 넘긴 뒤라 "지금 시각" 으로 보면 그룹1 이 된다 ----
    {
        as_disinfector();
        rtc_set(rel_date(17, 0, 0));
        washed(a, 0x91, 91); touch(a);                       // A host 17:00:00 · 창 17:00:00~17:03:00
        rtc_set(rel_date(17, 3, 0));
        washed(b, 0x92, 92);
        b.readErrBlock = SECTOR1_PROCESS; b.readErrSkip = 1; b.readErrTimes = 30;
        touch(b, 1, 4);                                     // 17:03:00 guest 커밋 · 확인 읽기 실패
        const int grpFirst = group_of(b);
        b.readErrBlock = SECTOR14_DISINFECTION_DETAIL; b.readErrSkip = 0; b.readErrTimes = 3;
        sim_advance_ms(1000);
        logs_clear(); touch(b, 1, 4);                       // 17:03:01 — 재시작 창(2초) 안 · A 의 창 밖
        const int leftErr = b.readErrTimes;
        b.readErrBlock = -1; b.readErrTimes = 0;
        const LocalDateTime s = get_ldt(b, SECTOR5_DISINFECTION_START);
        tlog("  S8 창 끝: 첫 그룹=%d 남은 주입=%d 다시 댄 뒤 그룹=%d start=%02u:%02u:%02u\n", grpFirst, leftErr, group_of(b),
             s.Time.Hour, s.Time.Minute, s.Time.Second);
        CHECK(grpFirst == 2 && leftErr == 0 && s.Time.Second == 1,
              "S8 전제: 첫 시도는 창 끝에서 둘째 · 다시 댄 것은 재시작(시작 시각 17:03:01) · 그룹 칸 읽기 3번 실패");
        CHECK(group_of(b) == 2, "S8 판정은 태그에 적힌 첫 시작 시각(17:03:00)으로 — 지금 시각으로 보면 1 로 덮인다");
    }

    done();
    for (;;) {}
}
