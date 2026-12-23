#include "DisinfectionProcessor.hpp"

void DisinfectionProcessor::DisinfectionProcess(
    int deviceNumber, const AlarmOption &alarmOption,
    DisinfectionOption &disinfectionOption, const ManagerOption &managerOption,
    const RecordOption &recordOption, DefaultRtc &rtc, LcdPrinter &printer)
{
    // ★[15차 사장님 A1 · 재론 금지] 거부(담당자 없음 · 세척 안 됨 · 담당자 로드 실패)는 이동 표시(mMovable)를 **내리지 않는다**
    //  (1.0 동일). 2.2.5~2.2.32 는 거부에 내렸는데, A→A(정상 운용)에서 거부 한 번으로 꺼냄·되넣음·끝남이 전부 1차 (재)종료가 되어
    //  2차·알람·횟수가 조용히 사라졌다(15차 III-C P1 · 같은 기기라 Other Machine 관문도 안 선다). 표시가 사라지는 것은
    //  새 1차 시작(욕조 재운용 · 재시작 창(2초) 안 1차 재시작 포함)과 재부팅뿐(사장님 B2: 액교환 중 새 스코프 끼어들기 없음).
    expire_write_error();   // 만료된 이동 실패 표지는 접촉마다 실제로 지운다(18차 — millis 한 바퀴 뒤 되살아남 방지)
    printer.Info(0, 2, F("       "));   // 앞 접촉의 그룹 표시를 지운다 — 그 7칸만(다른 문구는 제 줄을 스스로 지운다)
    int8_t shownGroup = 0;              // 이번 접촉이 시작이고 동시소독이면 1·2
    const int8_t valid = is_valid(recordOption, managerOption, printer);
    if (valid <= 0) return;
    if (!mCachedProcess.WashingStatus)
    {
        printer.Reject(0, 2, F("No Washing Info"));
        return;
    }
    const bool isMoved = mCachedProcess.MovementNeeded;
    bool isEnd  = (mCachedProcess.Rewrite == 2);
    bool isRestart = false;   // 더블터치 가드로 시작이 재실행됐는지

    // ★[15차 사장님 A2 · 재론 금지 · 16차 재설계 · 17차 보정] 이동 직후 재접촉은 이동 재확인 — 아무것도 안 쓰고 이동과 같은 꼬리(뒷정리·소리)만.
    //  이동 커밋(RW=0)은 닿았는데 확인 읽기가 끊겨 실패음이 나면 사람이 다시 대는데, 시작 갈래엔 더블터치 가드가 없어 그 접촉이
    //  이 기기의 2차 시작이 됐다(A→A 되넣음이 2차 종료 · A→B 도착기 Other Machine). 판정은 **"이 기기에서 이 스코프의 이동이
    //  Write Error 로 끝났고 10초 안"**(RAM 실패 표지)이 정본 — 이 기기의 RAM 이라 기기 조건이 필요 없고 A8 회복 경로(남의 1차
    //  스코프를 이동)의 찢김도 잡는다(17차 · 16차는 태그의 시작 기기와 비교해 A8 을 놓쳤다). 섹터6 시각 2초는 튐 방지로 **같은 기기**
    //  에서만(태그 시각이라 도착기의 2차 시작을 삼키지 않게) — 실패음 0.8초·환자정보 경고 1.6초가 이 창을 먼저 먹으므로 그 뒤 접촉은
    //  튐이 아니라 의도 접촉(= 2차 시작 · 15차의 2초 단독 판정이 대부분 못 잡은 이유). 표지는 **이동/종료가 성공하면 지운다** —
    //  커밋 전 실패(이동 18동작 중 절단 10 가운데 9) 뒤 재접촉 이동이 성공해도 표지가 남아 10초 안 되넣기(A→A 2차 시작)를
    //  삼켰다(17차 · 7갈래 독립 발견). 담당자 관문 **앞**에 둔다(일회성 ON 이면 관문이 먼저 거부했다).
    //  18차: 표지로 재확인한 뒤엔 표지를 지우지 않고 **2초만 더 살린다** — 재확인 직후의 튐(0.6초 뒤 한 번 더 읽힘)이 그 기기의 2차 시작이
    //  됐다(성공한 이동 뒤 튐은 섹터6 2초가 막는데 형제가 없었다). 2초 뒤 되넣기는 2차 시작.
    //  [18차 판정] A8 회복 경로(남의 1차 스코프를 이동)의 **성공한** 이동 직후 튐은 섹터6 판정의 "같은 기기" 가 시작 기기라 2차 시작이 된다
    //  — A8 × 튐이고 기록은 일관(그 기기의 2차)이라 둔다(고치려면 섹터6 기록의 기기번호를 읽어 견줘야 한다).
    bool reconfirmed = false;
    if (isMoved && !isEnd)
    {
        bool again = failed_just_now(mCachedTag.Number);
        if (!again && mCachedProcess.MachineNumber == deviceNumber)
        {
            const int8_t justMoved = started_just_now(SECTOR6_DISINFECTION_END, rtc, nullptr, kReconfirmWindowSec);
            if (justMoved < 0)
            {
                printer.CustomWarning(0, 2, 100, 4, F("Read Error"));   // 판정 불가 — 다시 대게
                return;
            }
            again = (justMoved == 1);
        }
        if (again)
        {
            shorten_write_error(mCachedTag.Number);   // 표지로 온 재확인이면 2초만 더(튐) · 섹터6 로 온 것이면 이 스코프의 표지가 없어 아무 일도 없다
            // 찢긴 이동이 못 한 뒷정리 — 자기 슬롯 비움 + 알람 해제(이동 갈래와 같은 줄)
            if (is_guest(mCachedTag.Number)) mGuestScopeNumber = kNoScope;
            else if (is_host(mCachedTag.Number)) { mHostScopeNumber = kNoScope; mStartTime = DateTime{}; }
            rtc.ClearAlarm(2);
            reconfirmed = true;
        }
    }
    if (!reconfirmed)
    {
    if (!try_load_manager_data(managerOption, isEnd, recordOption.GetManagerDisposability(), printer))
        return;

    bool isGuest = false;
    bool simultaneously = disinfectionOption.GetSimultaneousDisinfectionSlot() >= 2;
    if (simultaneously)
    {
        if (!is_host(mCachedTag.Number)) isGuest = is_guest(mCachedTag.Number);
    }

    bool ramKnew = true;   // 재시작 때 RAM 슬롯이 이 스코프를 알았나(모르면 앞 시도의 커밋 뒤 부수효과가 건너뛰어진 것)
    DateTime startDt{};
    if (isEnd)
    {
        // 더블터치 = 태그에 적힌 시작이 2초 안(host·guest 공통, 기록 실패·재부팅 뒤에도 태그가 답한다 · 사장님 10-09 · kRestartWindowSec).
        const int8_t just = started_just_now(isMoved ? SECTOR7_DISINFECTION_START : SECTOR5_DISINFECTION_START,
                                             rtc, &startDt);
        if (just < 0)
        {
            printer.CustomWarning(0, 2, 100, 4, F("Read Error"));   // 판정 불가 — 알람·슬롯·이동 플래그 그대로, 다시 대게
            return;
        }
        // ★[16차] 재시작은 **같은 기기**에서만(A2 재확인의 형제) — 창 안에 다른 기기에 대면 Other Machine 앞에서 그 기기로
        //  조용히 재시작돼 시작 기기가 바뀌었다(옛 기기 횟수 +1·알람 잔존). 다른 기기면 아래 종료 갈래 → Other Machine.
        if ((just || started_here_just_now(mCachedTag.Number)) && mCachedProcess.MachineNumber == deviceNumber)   // 태그 창 또는 소리(성공음·실패음) 뒤 2초(12-18 · 12-23)
        {
            simultaneously = false;
            isEnd = false;
            isRestart = true;   // 시작 재실행 — 앞 시도가 횟수를 올렸으면 다시 올리지 않는다
            ramKnew = is_host(mCachedTag.Number) || is_guest(mCachedTag.Number);
            // ★재시작인데 RAM 슬롯이 이 스코프를 모르면(앞 시도의 커밋이 확인 읽기에서 끊겨 set_guest/set_host 가
            //  안 불림) 태그에 **커밋된 DETAIL 그룹**을 믿는다 — 종전엔 RAM 만 보고 guest 를 host 로 다시 써서
            //  커밋된 그룹2 를 1 로 덮고 host·시간창을 그 스코프로 옮겼다(뒤 스코프가 guest 로 박혀 횟수 −1 ·
            //  14차 II-C P2-3). host 재시작은 그룹1 이라 행위 그대로.
            if (disinfectionOption.GetSimultaneousDisinfectionSlot() >= 2 &&
                !is_host(mCachedTag.Number) && !is_guest(mCachedTag.Number))
            {
                DisinfectionDetail committed{};
                if (mScanner.Read(isMoved ? SECTOR14_DISINFECTION_DETAIL2 : SECTOR14_DISINFECTION_DETAIL,
                                  &committed, 10) == RfidResult::Ok)
                    isGuest = (committed.GroupNumber == 2);
                else   // [사장님 12-16] 그룹 칸을 못 읽으면 첫 시도와 같은 판정 — 태그의 시작 시각이 host 시간창 안이면 둘째(종전: RAM → 그룹2 를 1 로 덮음)
                    isGuest = in_window(startDt, static_cast<int8_t>(disinfectionOption.GetSimultaneousDisinfectionDelay()));
            }
        }
    }

    // 이동 플래그는 **새 시작에서만** 내린다(1.0 동일) — 액교환 뒤 욕조 안 스코프 여럿을 차례로 이동시키는
    //  것이 의도다. ★12차 정정: `!isEnd` 만 보면 **이미 이동한 스코프를 한 번 더 댄 것**(Rewrite=0 이라 isEnd
    //  가 거짓)도 '새 시작' 으로 세어 플래그를 내렸다 → 그 뒤 욕조에 남은 스코프 **전부가 조용히 1차 종료**로
    //  기록되고 2차 소독이 유실됐다(과소 계수 = 액교환이 늦어진다 · GG2 P2-1). 5차 판정은 피해를 "다시 댄 그
    //  스코프" 로만 봤는데 실제로는 **남은 전부**였다 — 첫 접촉이 성공음이라 사람이 알 수도 없다.
    //  이미 이동한 스코프는 새 시작이 아니므로 세지 않는다(이 한 낱말이 주석의 원래 뜻을 되살린다).
    // 14차(사장님 09-28): 액교환한 **같은 소독기에 되넣어 2차**를 하는 흐름(A→A)이 정상 운용이다 — 그때 이 표시는
    //  2차 시작을 넘어 살아 있으므로, 이미 이동한 스코프(isMoved)의 종료 접촉은 아래에서 이동으로 받지 않는다.
    // [16차 판정] 같은 기기에서 1차 시작 2초 안의 액교환·이동 접촉은 재시작이 되어 여기서 표시를 내린다 — 농도 확인이
    //  먼저라 현장에 없다.
    if (mMovable && !isEnd && !isMoved) mMovable = false;

    if (isEnd)
    {
        // ★종료는 **태그에 적힌 시작 기기에서만** — 이동 표시(mMovable)는 RAM 이라 그 소독기가 재부팅되거나
        //  사라지고(15차 A1 뒤로 거부는 안 내린다), 그 뒤 도착 소독기에 대면 또 '종료' 로 처리돼 앞 기기의 종료
        //  시각·담당자를 **조용히 덮었다**(대장에서 도착기 소독이 사라져 소독 횟수 과소 = 액교환이 늦어진다 · FF2 P1-1).
        //  사장님 확인(09-27): 액교환 절차 없이 기기 간 이동하는 일도, 운용 중 기기번호를 바꾸는 일도 없다.
        //  Reject 는 시리얼 에코가 없어 PC 와이어 계약은 그대로다. [11차 판정 · 재론 금지] 이 거부를 PC 로그에도
        //  남기자(RejectDebug + 세척관리 문구 처리 = 양쪽 짝 출하)는 **하지 않는다**(사장님 09-27) — 사람은
        //  소독기 화면 글자와 거부음으로 안다.
        // [14차 사장님 판정 · 재론 금지] 이미 이동한 스코프(2차 중·2차 뒤)의 다른 기기 접촉도 **같은 `Other Machine`** 이다 —
        //  "이미 이동함" 안내로 바꾸지 않는다(동작·소리·태그 동일 · 흔한 착각에선 "기기2 로 가라" 가 더 맞는 힌트 · 문구를 안 늘린다).
        //  시작 2초 안의 다른 기기 접촉도 같다 — 재시작은 같은 기기에서만(16차 재시작 기기 조건). 단 그 기기가 액교환 상태(mMovable)면
        //  아래 A8 로 이동이다(17차 정정).
        // ★이미 이동한 스코프(isMoved)는 다시 이동하지 않는다 — 자기 기기면 2차 종료, 아니면 Other Machine.
        //  A→A 2차에서 이 기기의 이동 표시가 살아 있어 2차 종료가 '이동'(RW=0)으로 적혔고, 그 뒤 한 번만 더 대면
        //  시작 경로(더블터치 가드 없음)가 2차 시작을 지금 시각으로 다시 쓰고 종료는 미리채움·횟수 +1 이었다(14차 GG2 ⑧⑨).
        if ((!mMovable || isMoved) && mCachedProcess.MachineNumber != deviceNumber)
        {
            printer.Reject(0, 2, F("Other Machine"));
            return;
        }
        bool ok;
        const bool moving = mMovable && !isMoved;
        // [15차 사장님 A8 · 재론 금지] 액교환한 기기(mMovable)는 다른 기기에서 시작한 1차 스코프도 이동으로 받는다 — 회복 경로(t_gg1a S6)로 둔다.
        if (moving)
        {
            ok = disinfector_move(deviceNumber, isMoved, rtc, startDt);
        }
        else
        {
            // 형제 셋(세척 종료·소독 종료·이동 종료)에 같은 보정 — 7차엔 이 자리만 빠졌다(CC1 P1-2).
            //  사람 조작 없이도 방아쇠가 있다: 시작과 종료 사이에 RTC 전지가 방전되면 시계가 2026-01-01 로
            //  고정되고, 복구는 시작 경로에만 있어 종료 터치엔 안 듣는다 → 종료가 시작보다 268일 앞섰다.
            DisinfectionRecord endRecord{deviceNumber,
                                         not_before_start(startDt, rtc.GetCurrentLocalDateTime())};
            ok = disinfection_end(isMoved, endRecord);
        }
        // 종료·이동 기록 실패도 성공으로 알리지 않는다 — 슬롯·알람을 남겨 두고 재접촉을 유도.
        if (!ok)
        {
            printer.CustomWarning(0, 2, 100, 4, F("Write Error"));
            // 이동 실패는 커밋 전이든 뒤든 표지를 세운다 — 커밋 뒤면 재접촉이 재확인(A2) · 커밋 전이면 재접촉이 이동이고 그 성공이 아래에서 표지를 지운다
            if (mMovable && !isMoved) note_write_error(mCachedTag.Number);
            return;
        }
        clear_write_error(mCachedTag.Number);   // ★17차: 성공한 이동/종료 뒤엔 표지가 없어야 10초 안 되넣기가 2차 시작이 된다
        // ★자기 슬롯만 비운다 — 슬롯이 없는 스코프(다른 스코프에 host 를 넘겨준 뒤 끝나는 것)의 종료가
        //  현재 host 의 슬롯·시간창을 지우면, 그 창 안에 온 다음 스코프가 guest 가 아닌 host 로 기록됐다(5차 C P1-1).
        // [사장님 12-15] host 가 창 안·소독 시간 전에 끝나면(첫 스코프를 한 번 더 댐) 창과 host 번호를 남긴다 — 닫으면 창 안의
        //  둘째가 host(그룹 1)가 되어 한 배치가 2회로 세어졌다. host 번호를 남겨야 같은 스코프의 새 시작이 guest 가 안 된다.
        //  소독 시간 조건: 딜레이를 소독 시간보다 길게 둔 기기에서 정상 종료가 창을 남겨 다음 배치가 묶이지(횟수 모자람) 않게.
        const DateTime nowDt = rtc.GetCurrentDateTime();
        const bool earlyHostEnd = simultaneously && !moving &&
            in_window(nowDt, static_cast<int8_t>(disinfectionOption.GetSimultaneousDisinfectionDelay())) &&
            DefaultRtc::AddTimeSpan(mStartTime, alarmOption.GetTimeSlot2(), 0) > nowDt;
        if (isGuest) mGuestScopeNumber = kNoScope;
        else if (is_host(mCachedTag.Number) && !earlyHostEnd) { mHostScopeNumber = kNoScope; mStartTime = DateTime{}; }
        rtc.ClearAlarm(2);
    }
    else
    {
        // 새 시작이면 이 스코프의 슬롯은 묵은 것(종료 접촉 없이 회수한 지난 주기 · 재확인 없이 넘긴 찢긴 이동) — 먼저 버린다(19차).
        //  안 버리면 자기 시간창의 guest 가 되거나(그룹2 · 횟수 +0), 이 시작이 찢긴 뒤의 재시작이 횟수 보정을 건너뛰었다.
        if (!isRestart)
        {
            if (is_guest(mCachedTag.Number)) mGuestScopeNumber = kNoScope;
            if (is_host(mCachedTag.Number)) { mHostScopeNumber = kNoScope; mStartTime = DateTime{}; }
        }
        if (simultaneously)
        {
            // ★대입이어야 한다. 승격(|=)이면, 종료 터치 없이 회수된 guest 슬롯이
            //  남아 며칠 뒤 그 스코프를 단독 소독해도 계속 guest 로 판정되어
            //  소독 횟수가 오르지 않는다(액교환 주기 왜곡). 시간창 안에서만
            //  guest — 원래 의도대로 복원 (1.0 승계 결함, 2.2.5).
            // ★시간창은 host 시작 **뒤**만 — 시계를 뒤로 돌리면 지난 창이 되살아나, 단독 소독이 guest 로
            //  박히고 소독 횟수가 오르지 않아 그 소독이 액교환 주기에서 사라졌다(BB2 P2-3).
            isGuest = in_window(rtc.GetCurrentDateTime(),
                                static_cast<int8_t>(disinfectionOption.GetSimultaneousDisinfectionDelay()));
        }
        // 커밋 전 실패는 성공으로 알리지 않는다 — host·알람 없이 재접촉을 유도.
        if (!disinfection_start(deviceNumber, isMoved, isGuest, isRestart,
                                alarmOption, disinfectionOption, rtc))
        {
            printer.CustomWarning(0, 2, 100, 4, F("Write Error"));
            note_started(mCachedTag.Number);   // 실패음 뒤 2초 안에 다시 대면 재시작(사장님 12-23) — 빠진 횟수는 그 재시작이 올린다
            return;
        }
        consume_disposability();   // 일회성 담당자는 커밋된 시작에만 쓰인다
        if (disinfectionOption.GetSimultaneousDisinfectionSlot() >= 2) shownGroup = isGuest ? 2 : 1;
        // ★[16차] 재시작인데 RAM 이 이 스코프를 몰랐다 = 앞 시도의 커밋은 닿았는데 확인 읽기가 끊겨 커밋 뒤 부수효과(횟수·슬롯·
        //  알람)를 건너뛴 것 → 그 소독의 횟수를 여기서 올린다(guest 제외). 8·10차 판정은 "재접촉 = 종료" 전제라 횟수 −1(과소)을
        //  감수했는데, 창 안 재접촉은 재시작이 되어 리더가 알 수 있다. 창은 10-09 부터 2초 — 찢긴 커밋 뒤 재접촉이 창 안에 드는 것은
        //  실패음이 끝나고 곧바로 댈 때뿐이다(18차 시뮬: 실패 접촉 시작 뒤 1.2초면 초 위상의 78% · 1.4초 58% · 1.7초 28% · 실물은 더 낮다).
        //  창 밖이면 종료가 되어 횟수 −1 이 남는다(사장님 10-09 감수). 과다 쪽 대가(창 안 재부팅 뒤 더블터치 · X·Y·X)는 2초 창에선 사실상 안 닿는다.
        //  [사장님 12-23] 실패음이 끝난 뒤 2초 안도 창 안이다(실패한 시작의 note_started) — 횟수 −1 은 그보다 늦은 재접촉에만 남는다.
        //   (17차에 안 쓴 "시작 커밋 확인 실패 표지" 와 달리 상태를 안 늘린다 — 12-18 의 표지를 같이 쓴다)
        if (isRestart && !ramKnew && !isGuest) disinfectionOption.IncrementCount();
        if (isGuest) set_guest(mCachedTag.Number);
        else         set_host(mCachedTag.Number, rtc.GetCurrentDateTime());
        rtc.SetAlarm(2, alarmOption.GetTimeSlot2(), 0);
    }
    }   // !reconfirmed — 재확인은 이동과 같은 꼬리(지연·MaxCount·환자정보 소리)만 탄다
    complete_delay();

    if (disinfectionOption.GetMaximumCount() != 0)
    {
        if (disinfectionOption.GetMaximumCount() <= disinfectionOption.GetCount())
            // [13차 HH2 P3-5] 이 500×1 은 **클리어 태그 성공(액교환을 했다)** 과 같은 소리인데 뜻이 정반대다
            //  (액교환을 해야 한다). 접촉이 다르면 사람이 소리로 구별할 수 없다 — [15차 사장님께 물음(09-28) · 그대로 · 재론 금지](C1).
            printer.Notify(0, 2, 500, F("MaxCount Over"));   // return 하지 않는다 — 아래 환자정보 경고를 가렸다
    }
    if (hasnt_patient_info(recordOption))
        // 환자정보 없음 = 길게 2회(세척기와 같은 소리 — 종전엔 40ms 4회로 달랐다).
        printer.CustomWarning(0, 2, 400, 2, F("No Patient Info"));
    else
        util_buzzer();

    // 태그에 적은 그룹 번호를 3행에 남긴다(사장님 12-15) — 위 경고들이 3행을 지우므로 맨 끝에.
    if (shownGroup != 0) printer.Info(0, 2, shownGroup == 2 ? F("Group 2") : F("Group 1"));
    if (!reconfirmed && !isEnd) note_started(mCachedTag.Number);   // 성공한 시작·재시작 — 소리가 끝난 지금부터 2초(사장님 12-18)
}

// [5차 판정 · 재론 금지] 1.0 과 같은 설계라 둔다: ③ 태그의 소독 칸은 둘뿐 — 이동해 온 스코프는 다시 이동하지 않는다
//  (14차 정정 · 사장님 09-28 A→A 사실: 자기 기기면 2차 종료 · 다른 기기면 Other Machine — 종전 '2차 기록이 덮인다' 는 없어짐)
//  ⑥ 알람 슬롯은 기기당 하나(뒤 스코프가 앞 알람을 덮고, 앞 스코프의 종료·이동·재확인이 남은 스코프의 알람도 지움 · 1.0 동일 · 17차 실측)
//  ⑦ 이동+RTC 방전 복구가 1차 종료보다 앞설 수 있음
//  ⑧ 복구 추정의 세척 시간은 소독기 자신의 슬롯1(PC JSON 으로만 설정 — 이 추정 자체는 1.0 에 없고 09-23 결정)
//  ⑫ 일회성 ON 에서 담당자 미등록 종료는 담당자 0.
bool DisinfectionProcessor::disinfector_move(int deviceNumber, bool isMoved, DefaultRtc &rtc,
                                            const DateTime &startDt)
{
    // ★종료 기록을 먼저, 이동 커밋(Process)을 마지막에 — 반대면 종료 기록이 실패해도 태그가 '이동함' 으로
    //  굳어, 재접촉이 2호기 시작으로 넘어가 1호기 종료 시각을 영영 못 남긴다(프로젝트 "커밋은 마지막" 규칙).
    DisinfectionRecord record{deviceNumber, not_before_start(startDt, rtc.GetCurrentLocalDateTime())};
    if (!disinfection_end(isMoved, record)) return false;
    mCachedProcess.MovementNeeded = true;
    mCachedProcess.Rewrite        = 0;
    return write_process();
}

bool DisinfectionProcessor::disinfection_start(
    int deviceNumber, bool isMoved, bool isGuest, bool isRestart,
    const AlarmOption &alarmOption,
    DisinfectionOption &disinfectionOption, DefaultRtc &rtc)
{
    // [15차 사장님 A4 · 재론 금지] 5차의 `ClearSector(5)(6)` 선소거를 뺐다 — 그 중간 상태를 읽는 곳이 없다(서버·게이트웨이·
    //  세척기·재접촉 전부 커밋(write_process) 뒤만 본다 · 15차 III-I F4 추적) · 시작 접촉 동작 42→28. 아래 쓰기가 세 블록과
    //  자동 종료를 전부 덮으므로 지난 주기 기록이 새 시작에 섞일 길도 없다.

    // ★읽지 않는다 — DisinfectionDetail 은 정확히 10바이트(일시 8 + 그룹 2)이고 아래에서 둘 다 무조건
    //  덮어쓴다. 종전엔 읽기 실패가 시작을 취소했는데, 그 앞에서 이미 옛 기록을 지웠으므로
    //  "옛 기록 없음 + 새 시작 없음" 태그가 남았다. 성공 경로 바이트는 같다.
    DisinfectionDetail detail{};
    const uint8_t detailBlock = isMoved ? SECTOR14_DISINFECTION_DETAIL2 : SECTOR14_DISINFECTION_DETAIL;

    detail.GroupNumber = isGuest ? 2 : 1;

    Process newProcess{mCachedProcess.Status, 0, mCachedProcess.WashingStatus, 0,
                       deviceNumber, mCachedProcess.MovementNeeded, 0, 2};
    if (isMoved)
    {
        newProcess.DisinfectionStatus = 2;
        newProcess.DisinfectionCount  = 2;
    }
    else
    {
        newProcess.DisinfectionStatus = 1;
        newProcess.DisinfectionCount  = 1;
    }
    mCachedProcess = newProcess;

    const auto current = get_adjuest_start_time(rtc.GetCurrentDateTime(), rtc, alarmOption.GetTimeSlot1(), isGuest);
    if (current == DateTime{static_cast<uint32_t>(0)}) return false;   // [5차 판정 · 재론 금지] 호출자가 'Write Error' 로 알린다(실은 읽기) — 커밋 없음·조치 동일(다시 댐)

    // 방금 시계가 복구됐으면 미뤄 둔 교환일을 먼저 기록 — 이 스코프 태그에도 맞는 교환일이 들어가게.
    if (disinfectionOption.HasPendingClear() && !rtc.IsUnsynced())
        disinfectionOption.ApplyPendingClear(rtc.GetCurrentLocalDateTime());
    detail.DateTime = disinfectionOption.IsClearDateTimeEmpty()
        ? rtc.GetCurrentLocalDateTime()
        : disinfectionOption.GetClearDateTime();

    DisinfectionRecord record{
        deviceNumber,
        LocalDateTime{
            LocalDate{current.year(), current.month(), current.day()},
            LocalTime{current.hour(), current.minute(), current.second()}}};

    const uint8_t startBlk = isMoved ? SECTOR7_DISINFECTION_START : SECTOR5_DISINFECTION_START;
    const uint8_t keyBlk   = isMoved ? SECTOR7_DISINFECTION_START_MANAGER_KEY  : SECTOR5_DISINFECTION_START_MANAGER_KEY;
    const uint8_t nameBlk  = isMoved ? SECTOR7_DISINFECTION_START_MANAGER_NAME : SECTOR5_DISINFECTION_START_MANAGER_NAME;

    if (mScanner.Write(startBlk, &record, 10) != RfidResult::Ok) return false;
    if (!write_manager_key(keyBlk)) return false;     // 정본(RecordProcessor) — 세척과 같은 바이트
    if (!write_manager_name(nameBlk)) return false;
    if (mScanner.Write(detailBlock, &detail, 10) != RfidResult::Ok) return false;

    // ★미리 채우는 자동 종료도 **커밋 앞**에 둔다 — "종료 시각이 빌 수 없다"(사장님 09-23)가 안전망인데,
    //  커밋 뒤에 두면 실패해도 성공음이 나서 "시작은 있고 종료는 0" 인 태그가 조용히 나갔다.
    DisinfectionRecord autoEnd{record};
    autoEnd.DateTime = add_datetime(current, alarmOption.GetTimeSlot2(), record.DateTime.Time.Second);
    if (!disinfection_end(isMoved, autoEnd)) return false;

    // Process(소독 시작 플래그)는 **커밋** — 기록이 모두 성공한 뒤에 쓴다.
    // 앞에 두면 중간 실패 시 "소독했다"는 플래그만 서고 시작·종료 기록이 0 인
    // 태그가 남아, 서버가 3단 거부를 통과해 빈 시각을 등록한다
    // (1.0 승계 결함 — 2.2.5 수정). 세척 경로는 원래 이 순서였다.
    if (!write_process()) return false;

    // 더블터치로 "시작"이 재실행된 경우에는 여기서 횟수를 올리지 않는다
    // (창 안에 두 번 대면 소독 1회에 횟수 2가 되던 것 — 2.2.5 수정 · 창은 2초 · 15차에 10초였다가 사장님 10-09 로 2초).
    // [8차 판정 · 재론 금지] 커밋(위 write_process)이 확인 읽기에서 끊기면 여기까지 오지 못해 횟수가 안 오른다.
    //  16차 사실: 창(2초) 안 재접촉은 재시작이 되고, RAM 이 이 스코프를 모르면 호출자가 그 횟수를 올린다 — 창을 넘긴
    //  재접촉은 종료가 되어 횟수 −1 이 남는다(액교환 주기가 1회 늦어진다 · CC2 P3-2). 12-23 부터 창은 실패음이 끝난 때부터 2초다.
    //  순서를 바꾸면 **실패한 시작도 횟수를 올린다** — 그쪽이 더 나쁘다(횟수는 액교환 주기의 근거다).
    // [10차 판정 · 재론 금지] 같은 창에서 **횟수만 빠지는 게 아니다** — 호출자의 커밋 뒤 부수효과(host/guest
    //  슬롯·일회성 담당자 소모·알람)도 건너뛴다. 창 안 재접촉(재시작)은 이것들과 횟수를 되찾는다(16차). 재접촉이 없거나
    //  **창(실패음이 끝난 뒤 2초 · 12-23) 밖이면**(종료로 처리된다)
    //  동시소독 시간창 안 둘째 스코프가 host 로 기록돼 **PC 대장에 그룹0001 행이 둘**(한 배치가 2회)로 남는다
    //  (시작 동작 28 중 커밋 뒤 1자리 · EE2 실측 · 16차 IV-I 재측정).
    //  ★사장님 현장 사실(09-27): **동시소독을 쓰는 병원이 많다**(소독만 2개 동시 · 설정기 '동시소독 슬롯'=2).
    //   그래도 그대로 둔다 — 재접촉이 없을 때 남는 방향이 대장 **과다 계수**(액교환이 일러진다 = 안전)이고, 슬롯 확보를
    //   커밋 앞으로 옮기면 커밋 앞 절단점 대부분(11차 실측 43 중 35 · A4 전 동작 수)에 **유령 host**
    //   (과소 계수 = 오염된 액으로 계속 소독)가 생긴다. 재접촉이 없으면 리더는 카드가
    //   떠난 뒤 "커밋됐는지" 를 알 방법이 없어(확인 읽기도 실패) 국소적으로 복구할 정보가 없다.
    //   다시 볼 조건: 같은 소독기에서 **동시소독 창 안에 그룹0001 행이 둘**인 대장.
    //   ★11차 정정: 그 패턴은 **이 결함만 만드는 것이 아니다** — 배치 도중 그 소독기가 **재부팅**되면 RAM 의
    //    host·시간창이 사라져 창 안 둘째 스코프가 host 가 된다(FF2 P3-2 실측). 패턴을 보면 원인을 둘로
    //    나눠 봐야 한다(찢긴 커밋 / 재부팅). 12-15 병원 자료의 흔한 원인은 셋째 — 첫 스코프를 한 번 더 댄 종료가
    //    창을 닫은 것(이제 닫지 않는다 · 호출자 종료 갈래). 게다가 "소독 20분" 전제도 설정값에 달렸다 — 동시소독 딜레이는
    //    **최대 120분**까지 둘 수 있어(DisinfectionOption 의 constrain) 20분을 넘겨 둔 현장이면 정상 배치 둘도
    //    같은 패턴을 낸다.
    // [11차 판정 · 재론 금지] 슬롯 판정은 **스코프 번호**로만 한다(`is_host(mCachedTag.Number)`) — 번호가 같은
    //  카드가 두 장 돌면(재발급 뒤 옛 카드 잔존·번호 중복 발급) 둘째 카드가 곧 host 가 되어 횟수가 하나 더 오른다
    //  (19차 — 새 시작이 같은 번호의 슬롯을 버리므로 · 종전엔 셋째)
    //  (과다 계수 = 액교환이 일러지는 안전한 방향 · FF2 P3-1). 번호 대신 UID 로 바꾸면 재발급한 카드가 남의
    //  슬롯을 못 물려받아 정상 이동·재발급 흐름이 깨진다 → 그대로 둔다. 근본 대책은 **번호 중복 발급을 막는 것**.
    if (!isGuest && !isRestart) disinfectionOption.IncrementCount();
    return true;
}

bool DisinfectionProcessor::disinfection_end(bool isMoved, DisinfectionRecord &record)
{
    const uint8_t recBlk  = isMoved ? SECTOR8_DISINFECTION_END : SECTOR6_DISINFECTION_END;
    const uint8_t keyBlk  = isMoved ? SECTOR8_DISINFECTION_END_MANAGER_KEY  : SECTOR6_DISINFECTION_END_MANAGER_KEY;
    const uint8_t nameBlk = isMoved ? SECTOR8_DISINFECTION_END_MANAGER_NAME : SECTOR6_DISINFECTION_END_MANAGER_NAME;

    // ★담당자를 먼저, **시각을 마지막에** — 반대면 담당자 블록만 실패했을 때 "새 종료 시각 + 옛 담당자" 쌍이
    //  남는다(옛 담당자 = 종료·이동 접촉이면 이번 주기 시작이 미리 채운 담당자 · 미리채움이면 지난 주기 담당자).
    if (!write_manager_key(keyBlk)) return false;     // 정본(RecordProcessor) — 세척과 같은 바이트
    if (!write_manager_name(nameBlk)) return false;
    return mScanner.Write(recBlk, &record, 10) == RfidResult::Ok;
}

DateTime DisinfectionProcessor::get_adjuest_start_time(DateTime current, DefaultRtc &rtc, int8_t washingMinutes, bool isGuest)
{
    WashingRecord record{};
    if (mScanner.Read(SECTOR2_WASHING_START, &record, 10) != RfidResult::Ok)
        return DateTime{static_cast<uint32_t>(0)};

    const auto startTime = DefaultRtc::ToDateTime(record.DateTime);
    if (!startTime.isValid()) return current;   // 손상 기록은 버린다 — 연도 0xFFFF 등은 DefaultRtc::ToDateTime 의 연도 관문이 무효로 만든다(RTC 2047 방지)
    // 시계를 "세척 종료 + 1분" 으로 맞추는 경우는 둘(+1분 = 세척기→소독기 이동 시간 · 2026-08-09 확정):
    //  ① 방전 복구 — 시계가 기준일 앞(`IsUnsynced`)이고 세척 시작이 소독기 시각보다 늦다(1.0 동일 · 둘째도).
    //  ② [사장님 12-15] 시계가 맞아도 **세척 종료**가 소독기 시각보다 5분 이상 · 60분 이하로 늦다 — 둘째(guest)는 제외
    //     (7차 "시계가 맞으면 안 따라감" 을 바꿈). 비교를 세척 시작으로 하면 세척 시간만큼 범위가 밀려 1시간 넘게 옮겼다.
    const bool unsyncedLate = startTime >= current && rtc.IsUnsynced();
    if (!unsyncedLate && isGuest) return current;
    WashingRecord endRecord{};
    if (mScanner.Read(SECTOR3_WASHING_END, &endRecord, 10) != RfidResult::Ok)
        return unsyncedLate ? DateTime{static_cast<uint32_t>(0)} : current;   // ②의 읽기 실패는 시작을 막지 않는다(안 따라감)
    // 종료 기록이 비었거나(0) 지난 주기면 "세척 시작 + 설정된 세척 시간" 으로 추정한다
    // (사장님 09-23). 0 에 +1분 하면 unixtime 이 돌아 RTC 가 2043년에 굳는다.
    auto base = DefaultRtc::ToDateTime(endRecord.DateTime);
    if (!base.isValid() || base < startTime)
        base = DefaultRtc::AddTimeSpan(startTime, washingMinutes, 0);
    const bool farLate = base >= DefaultRtc::AddTimeSpan(current, kClockFollowMin, 0) &&
                         base <= DefaultRtc::AddTimeSpan(current, kClockFollowMaxMin, 0);
    if (!unsyncedLate && !farLate) return current;
    const auto endTime = DefaultRtc::AddTimeSpan(base, 1, 0);
    rtc.SetDateTime(endTime);
    return endTime;
}
