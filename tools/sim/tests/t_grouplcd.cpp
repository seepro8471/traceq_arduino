// 소독기 3행의 동시소독 그룹 표시(2.2.38 · 사장님 12-15). 실제 화면 행(lcd_row)을 태그에 적힌 그룹과 맞춰 본다.
#include "common.h"

static SimCard a, b;
static unsigned char mk[ManagerOption::KEY_SIZE]  = {'M', 'G', 'R', '1'};
static unsigned char mn[ManagerOption::NAME_SIZE] = {'K', 'I', 'M'};

#define ROW_G1    "Group 1             "
#define ROW_G2    "Group 2             "
#define ROW_BLANK "                    "

static bool row2_is(const char *want)
{
    const bool ok = strcmp(lcd_row(2), want) == 0;
    if (!ok) tlog("  row2=[%s] want=[%s]\n", lcd_row(2), want);
    return ok;
}
static int group_of(const SimCard &t, uint8_t blk = SECTOR14_DISINFECTION_DETAIL)
{
    DisinfectionDetail d{};
    memcpy(&d, t.data[blk], sizeof(d));
    return d.GroupNumber;
}
static void washed(SimCard &t, uint8_t uid, int no, uint8_t status = 1)
{
    char id[10], ser[10];
    snprintf(id, sizeof(id), "SC%04d", no);
    snprintf(ser, sizeof(ser), "S%04d", no);
    make_tag(t, uid, SCOPE_TYPE_TAG, no, id, ser);
    set_process(t, Process{status, 0, 1, 0, 1, false, 0, 1});
    set_record(t, SECTOR2_WASHING_START, 1, rel_date(9, 0, 0));
    set_record(t, SECTOR3_WASHING_END, 1, rel_date(9, 4, 0));
}
static void as_disinfector(uint8_t slot)
{
    deviceOption.SetType('D');
    hard_reset(false, 2);
    deviceOption.SetNumber(2);
    managerOption.SetData(mk, mn);
    recordOption.SetManagerDisposability(false);
    recordOption.SetPatientCheck(false);
    disinfectionOption.SetSimultaneousDisinfectionSlot(slot);
    disinfectionOption.SetSimultaneousDisinfectionDelay(3);
    disinfectionOption.SetMaximumCount(0);
    disinfectionOption.SetCount(0);
}

int main()
{
    rtc_set(rel_date(10, 0, 0));
    boot('D');

    // ── ① 첫 스코프 1 · 딜레이 안 둘째 2 · 딜레이 뒤 셋째 1 ──
    as_disinfector(2);
    washed(a, 0x11, 11);
    washed(b, 0x12, 12);
    touch(a);
    CHECK(group_of(a) == 1 && row2_is(ROW_G1), "① 첫 스코프: 태그 1 · 3행 Group 1");
    CHECK(strncmp(lcd_row(3), "00011", 5) == 0, "① 4행 스코프 번호는 그대로");
    sim_advance_ms(20UL * 1000);
    touch(b);
    CHECK(group_of(b) == 2 && row2_is(ROW_G2), "① 둘째: 태그 2 · 3행 Group 2");
    run_loops(20);
    CHECK(row2_is(ROW_G2), "① 다음 태그까지 남는다(홈 갱신이 지우지 않는다)");

    // ── ② 종료 접촉은 3행을 비운다(성공음만 나는 길) ──
    sim_advance_ms(60UL * 1000);
    touch(a);
    CHECK(row2_is(ROW_BLANK), "② 종료 접촉: 앞 표시가 안 남는다");

    // ── ③ 딜레이를 넘긴 둘째는 1 ──
    washed(a, 0x13, 13);
    washed(b, 0x14, 14);
    sim_advance_ms(5UL * 60 * 1000);
    touch(a);
    CHECK(row2_is(ROW_G1), "③ 새 첫 스코프 Group 1");
    sim_advance_ms(4UL * 60 * 1000);
    touch(b);
    CHECK(group_of(b) == 1 && row2_is(ROW_G1), "③ 딜레이(3분) 뒤 둘째: 태그 1 · Group 1");

    // ── ④ 둘째를 2초 안에 다시 댐(재시작) — 여전히 2 ──
    washed(a, 0x15, 15);
    washed(b, 0x16, 16);
    sim_advance_ms(5UL * 60 * 1000);
    touch(a);
    touch(b, 2, 4);
    touch(b, 2, 4);
    CHECK(group_of(b) == 2 && row2_is(ROW_G2), "④ 재시작한 둘째: 태그 2 · Group 2");

    // ── ⑤ 환자정보 없음 경고가 있어도 끝에 남는다 ──
    washed(a, 0x17, 17, 0);
    sim_advance_ms(5UL * 60 * 1000);
    recordOption.SetPatientCheck(true);
    logs_clear();
    touch(a);
    CHECK(lcd_has("No Patient Info"), "⑤ 경고가 실제로 나왔다(양성대조)");
    CHECK(row2_is(ROW_G1), "⑤ 경고 뒤에 Group 1");
    recordOption.SetPatientCheck(false);

    // ── ⑥ MaxCount 경고 뒤에도 남는다 ──
    disinfectionOption.SetMaximumCount(1);
    disinfectionOption.SetCount(5);
    washed(a, 0x18, 18);
    sim_advance_ms(5UL * 60 * 1000);
    logs_clear();
    touch(a);
    CHECK(lcd_has("MaxCount Over"), "⑥ 경고가 실제로 나왔다(양성대조)");
    CHECK(row2_is(ROW_G1), "⑥ 경고 뒤에 Group 1");
    disinfectionOption.SetMaximumCount(0);

    // ── ⑦ 거부(세척 안 한 태그)에는 앞 표시가 안 남는다 ──
    washed(b, 0x19, 19);
    set_process(b, Process{1, 0, 0, 0, 1, false, 0, 1});
    logs_clear();
    touch(b);
    CHECK(lcd_has("No Washing Info") && row2_is(ROW_BLANK), "⑦ 거부 뒤 3행 공백");

    // ── ⑧ 동시소독 1 인 소독기는 아무것도 안 나온다 ──
    as_disinfector(1);
    washed(a, 0x1A, 20);
    sim_advance_ms(5UL * 60 * 1000);
    touch(a);
    CHECK(get_process(a).Rewrite == 2, "⑧ 시작이 기록됐다(양성대조)");
    CHECK(row2_is(ROW_BLANK), "⑧ 동시소독 1: 3행 공백");

    done();
}
