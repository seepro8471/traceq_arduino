#pragma once

#include "RecordProcessor.hpp"
#include "TraceQ_Arduino/data/DisinfectionRecord.hpp"
#include "TraceQ_Arduino/data/WashingRecord.hpp"
#include "TraceQ_Arduino/ui/UserInterface.hpp"

class DisinfectionProcessor : protected RecordProcessor
{
public:
    DisinfectionProcessor(Tag &tag, TagSerial &tagSerial, Process &process, RfidController &scanner)
        : RecordProcessor(tag, tagSerial, process, scanner) {}

    // 소독기(D)의 매니저 태그 저장은 이 인스턴스의 SaveManagerData를 써야
    // 일회성 플래그(mDisposabilityFlag)가 소독 과정과 같은 곳에 충전된다.
    // (1.0은 washingProcessor에 저장하는 인스턴스 불일치 버그가 있었음)
    using RecordProcessor::SaveManagerData;
    using RecordProcessor::ResetDisposability;
    using RecordProcessor::ExpireStarted;
    using RecordProcessor::RenewStarted;

    void DisinfectionProcess(int deviceNumber, const AlarmOption &alarmOption,
                             DisinfectionOption &disinfectionOption, const ManagerOption &managerOption,
                             const RecordOption &recordOption, DefaultRtc &rtc, LcdPrinter &printer);

    void SetMovable() { mMovable = true; }

protected:
    bool disinfector_move(int deviceNumber, bool isMoved, DefaultRtc &rtc, const DateTime &startDt);
    /// \param isRestart 더블터치(재시작 창 2초)로 "시작"이 재실행된 경우 — 여기서는 소독 횟수를 올리지 않는다
    ///                  (앞 시도가 커밋 뒤 못 올렸으면 호출자가 올린다 · 16차).
    /// \return 커밋(Process 기록)까지 성공했는가 — false 면 커밋이 확인되지 않았다(새 시작 블록 일부는
    ///         이미 됐을 수 있고, 확인 읽기만 실패했으면 커밋도 태그에 있다).
    bool disinfection_start(int deviceNumber, bool isMoved, bool isGuest, bool isRestart,
                            const AlarmOption &alarmOption,
                            DisinfectionOption &disinfectionOption, DefaultRtc &rtc);
    bool disinfection_end(bool isMoved, DisinfectionRecord &record);

private:
    // 스코프 번호는 int16 이다 — uint8 로 받으면 5번과 261번이 같아지고,
    // 255번이 "빈 슬롯" 센티널과 구별되지 않는다 (1.0 승계 결함, 2.2.5).
    static constexpr int16_t kNoScope{-1};
    // 시계가 맞는 소독기가 세척기를 따라가는 범위 — 세척 종료가 5분 이상 · 60분 이하로 늦을 때(사장님 12-15)
    static constexpr int8_t  kClockFollowMin{5};
    static constexpr int8_t  kClockFollowMaxMin{60};
    bool is_host(int16_t n) const  { return mHostScopeNumber == n; }
    bool is_guest(int16_t n) const { return mGuestScopeNumber == n; }
    void set_host(int16_t n, const DateTime &now) { mHostScopeNumber = n; mStartTime = now; }
    void set_guest(int16_t n) { mGuestScopeNumber = n; mStartTime = DateTime{}; }
    /// 동시소독 시간창(host 시작 ~ +분) 안인가 — guest 판정과 host 의 이른 종료가 같은 판정을 쓴다. 창이 비었으면(DateTime{}) 거짓.
    bool in_window(const DateTime &now, int8_t minutes) const
    { return now >= mStartTime && DefaultRtc::AddTimeSpan(mStartTime, minutes, 0) >= now; }

    /**
     * \brief 소독 시작 시각 보정.
     *
     * 태그의 세척 시작 시각이 현재 시각보다 늦고 소독기 시계가 아직 안 맞춰졌으면(`IsUnsynced`),
     * 또는 시계가 맞아도 세척 종료가 5분 이상 · 60분 이하로 늦으면(동시소독 둘째 제외 · 사장님 12-15) RTC가 뒤처진 것으로 판단하고,
     * "세척 종료 시각 + 1분"으로 소독기 RTC를 복구한 뒤 그 시각을
     * 반환한다. RTC 자동 복구는 1.0과 동일하며, +1분(이동 시간 반영)은
     * 2026-08-09 사용자 확정 사양. (2.0 초기 재작성에서는 RTC 복구가 소실되고
     * +3분 가산만 있었음.) 종료 기록이 0·지난 주기면 "세척 시작 + 설정된 세척 시간"
     * 으로 추정한다(2026-09-23 사용자 확정).
     *
     * \return 보정된 시각. 세척 시작 읽기·방전 복구의 종료 읽기 실패 시 DateTime{0} (호출측에서 중단).
     */
    DateTime get_adjuest_start_time(DateTime current, DefaultRtc &rtc, int8_t washingMinutes, bool isGuest);

    DateTime mStartTime{};   // 동시소독 시간창의 기준(host 시작 시각)
    int16_t  mHostScopeNumber{kNoScope};
    int16_t  mGuestScopeNumber{kNoScope};
    bool     mMovable{false};
};
