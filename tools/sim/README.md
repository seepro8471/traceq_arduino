# 펌웨어 시뮬레이터 행위 시험 (2026-09-22 신설)

제품 코드(`src/main.cpp` + `lib/TraceQ_Arduino/src` 전부)를 **실물 헤더·avr-g++ LTO** 로 그대로 빌드해
avr-gdb 내장 AVR 시뮬레이터에서 `setup()`/`loop()`/`serialEvent()` 를 돌린다. 하드웨어에 닿는 함수만 가짜다.

- `fakes/fake_mfrc522.cpp` — MFRC522 멤버 함수를 카드 모델로 정의(ISO14443-3 상태: IDLE/READY/ACTIVE/AUTH/HALT,
  nested 인증 규칙, 인증·쓰기 실패·필드 이탈·리더 쪽 읽기 오류·HaltA 유실 주입).
- `fakes/fake_hw.cpp` — DS3231(시계 조작), LCD(출력 기록), EEPROM(RAM), Serial(입출력 기록), 부저(펄스 길이), 버튼 스크립트,
  `util_soft_reset` 가로채기(시험으로 복귀).
- 사용 (Git Bash): `bash tools/sim/runall.sh "D:/TraceQ_Mega" <출력 폴더>`
  — 등록 시험(`runall.sh` 의 `T`·`T2` — 10-13 기준 80종) 요약 · 끝에 `tests/t_*.cpp` 중 미등록을 `!! 미등록:` 으로 찍는다.
  출력 폴더는 **공백 없는 새 경로**로 — 이미 있고 비어 있지 않으면 우리가 남긴 표식(`.simout`)이 있어야 지우고 다시 쓴다(18차 · 엉뚱한 폴더를 지우지 않게).
  한 개만: `build.sh <루트> <출력> tests/t_x.cpp` 후 `run.sh <출력>/t_x.elf`.
  `build.sh` 는 요청된 시험의 옛 elf 를 먼저 지운다(빌드 실패면 elf 없음) · `run.sh` 종료코드 0 은 done() 도달·요약 있음·pass>0·fail=0 일 때뿐.
  `runall.sh` 의 빨강 수는 요약의 `fail=` 이다(19차 — FAIL 줄 수로 세면 1건이 2로, 줄 없는 실패는 0 으로 셌다). `main` 이 다시 들어오면
  (리셋 벡터로 튐) `run.sh` 가 `!! main re-entered` 를 찍고 끝낸다 — 요약이 없어 빨강이다. `runallsp.sh`·`runsp.sh` 에도 같은 인자·표식 가드가 있다.
- 필요: PlatformIO 로 한 번 빌드해 둔 `.pio\libdeps\megaatmega2560`(ArduinoJson·RTClib·BusIO·LCD 헤더).

주의 (겪은 것)
- gdb 시뮬레이터는 `.data` 초기값을 RAM 에 넣지 못한다 → `run.sh` 가 `main` 진입 때 ELF 의 .data 를 복원한다(그 전엔 전역이 0).
  전역 생성자는 그 전에 돈다 — 생성자가 `.data` 를 읽는 전역이 생기면 첫 부팅만 실물과 달라진다(지금 제품 전역 16개는 차이 0 · 19차 실측).
- LTO 를 끄면 메뉴 재귀가 꼬리호출로 바뀌어 재현되지 않는다 → 제품과 같이 LTO(`LTO=0` 으로 끌 수 있음).
- gdb 명령 안의 경로는 `cygpath -m` 으로 넘긴다(`/c/...` 면 파일을 못 열고 멈춘다).
- 음성대조는 결과 줄(`==>`)이 있는지부터 본다 — 없으면 "잡힘/놓침"이 아니라 실행 실패다. TIMEOUT 이면 `g_log` 도 없다.
- **재부팅은 `hard_reset()`**(`common.h`) — `setup()` 만 다시 부르면 RAM 전역이 살아남아 "재시작 뒤" 결함을 못 본다(3차 감사에서 실제로 놓침).
- 시뮬레이터 RAM 은 0x200~0x7FFF(약 31.5KB) — `SimCard`(≈1.2KB)를 많이 정적으로 두면 **스택과 겹쳐 시험이 조용히 틀린 결과**를 낸다
  (09-23: 카드 16장 → `.bss` 34KB → 뒤쪽 시험 4개가 거짓 빨강, 멈추지도 않았다). `build.sh` 가 `.data+.bss > 28000B`(`RAM_LIMIT`) 면 빌드를 실패시킨다.
  **카드는 2~4장만 두고 돌려쓸 것** — `make_tag` 이 카드를 완전히 초기화하므로 재사용이 안전하다(동시에 살아 있어야 하는 쌍만 따로 둔다).
- 카드를 뗀 뒤 1루프만 돌리면 디바운스(3회 무응답) 때문에 같은 태그가 다시 처리되지 않는다 — `touch()` 의 기본 4루프를 지킬 것.
- 음성대조 변이는 HEAD 가 아니라 **저장소 사본**(`git archive` 또는 복사)에 적용한다 — 작업 트리를 건드리면 회귀와 섞인다.

이 장치가 증명하지 못하는 가정 (실기로만 닫힌다 — 3차 G 갈래)
1. ✅**실기 확인(09-24)** "정지시키지 못한 카드는 REQA 에 한 번 걸러 응답한다" — 스코프 태그를 30초 올려 둬도 1회만 처리됐다(폴링 ~1000회).
2. ✅**실기 확인(09-24)** "인증 실패 → 카드 IDLE" — 타사 카드를 30초 올려 둬도 경고 1회였다.
3. "쓰기 NACK → 카드 IDLE" — **도구 안에서 자기모순(15회차 III-J H1) · 실기 미확인 · [10-05 사장님 판정 · 재론 금지] 이대로 둔다**
   (실사용은 실기 확인: 실패음 뒤 다시 대면 정상 · 실물로 닫을 진단은 없다 — `integrity` env 는 SPI 오류 건수만 잰다). `failWriteAt` 은 NACK 뒤 카드 IDLE(이 가정),
   `nackBlock`·KEY_A 트레일러 쓰기 NACK 은 카드가 AUTH 로 산다(반대) — 실물은 한 가지다(데이터시트 EV1 Rev 3.2 에 NAK 뒤 상태 서술 없음).
   IDLE 에 기대는 시험: `failWriteAt` 을 쓰는 t_disinfect·t_rfid·t_notify·t_hh2w·t_hh2g·t_hh2s · 산다에 기대는 시험: t_hh1a 2b·3a · t_hh1b 5a·5a2 ·
   t_ii2 ②c · t_ii18 A9 둘 (17차 V-J k1 실측 · t_gg2m ⑫g 는 `nackBlock` 이지만 두 모델 모두 같은 결과).
4. 게이트웨이 조각 시험은 `serial_queue` 의 도착 시각 하나에 기댄다(실물 USB-CDC 간격은 실측 필요).

가짜가 실물과 다르다고 아는 곳
- 제품 정상 경로에선 도달 불가: HALT 카드가 다른 명령을 받으면 IDLE 로 돌림 · 인증 실패 때 리더 Crypto1 을 스스로 끔 ·
  KEY_B 인증 가능 판정을 C2 비트 하나로(010/100/101 접근조건은 틀림) · 데이터 블록 접근조건 무시.
- 제품 경로에서 닿는 것(시험 결과가 여기에 기댈 수 있다):
  - 쓰기 NACK 뒤 카드 상태가 둘로 갈린다 — `nackBlock`·KEY_A 트레일러 NACK 은 카드가 산다(AUTH), `failWriteAt` 은 IDLE(가정 3).
  - **2.2.42 부터 제품이 카드 쪽 오류 뒤 같은 태그를 다시 골라 재시도한다** — `failWriteAt` 한 번·작은 `readErrTimes` 는 접촉 안에서 회복된다
    (읽기 한 번 = 시도 최대 3회 · 종전 2회). "끝내 실패" 가 전제인 시험은 `failWriteTimes = 3`(카드는 그대로 · 쓰기만 이어서 거절)이나
    `leaveAtFail`(그 쓰기에서 접촉이 끊김)을 쓰고, 읽기는 횟수를 그 만큼 늘린다. 회복이 일어났는지는 시험 출력만으로는 안 보일 수 있다 —
    고장을 넣은 시험을 고칠 때는 **회복된 동작이 있었나**를 따로 센다(2.2.42 에서 `t_hh2s` S9 가 초록인 채 전제를 잃었던 것을 그렇게 찾았다).
    그 밖의 2.2.42 장치: `awayMs`(떠났다가 그 ms 뒤 돌아옴) · `g_wakeups`(WUPA 수) · `g_noCardOps`(없는 태그에 시도한 동작 수) ·
    `g_onBuzzPulse`(부저 펄스가 끝날 때마다 불림 — "실패음이 울리는 동안" 태그를 뗐다 댄다).
  - 쓰기 찢김·데이터 ACK 유실(써졌는데 실패 보고) 주입이 없다 — 쓰기는 전부 반영 아니면 전혀 안 씀.
  - 카드 동작 시간 0(인증·읽기·쓰기가 시간을 안 쓴다) — 접촉 예산은 `t_ops` 의 동작 수로만 잠긴다.
  - LCD 20칸 넘는 글자는 버린다 — 실물 HD44780 20x4 는 0행→2행, 1행→3행으로 넘어가 잔상이 남는다.
  - 트레일러 읽기가 저장된 키 바이트를 그대로 돌려준다 — 실물은 KEY_A 를 00 으로, 읽기 불가 KEY_B 도 00 으로 준다.
  - DS3231 초 위상 고정 — `rtc_set` 순간이 늘 초의 0ms 라 더블터치 2초 창이 시뮬에선 늘 2초, 실물에선 위상 따라 1~2초.
  - **큰 시각 점프 뒤 첫 접촉 루프에서 알람이 울린다**(2.4초 막힘 · 13종에서 관측) — 실물이면 쉬는 동안 이미 울렸을 알람이다. 그래서
    "종료가 알람을 지운다" 를 잠그려면 **알람 전 시각**에 종료해야 한다(17차: t_disinfect·t_smoke 의 옛 잠금이 늘 참이었다).
  - `run_loops` 는 Arduino 코어의 `serialEventRun`(loop 마다 serialEvent) 을 흉내 내지 않는다 — 코어처럼 바꿔 32종을 돌려도 결과 동일(17차).
  - `hard_reset` 이 못 지우는 것: 제품의 유일한 함수 static `sTailOfTruncated` · `g_ms`(millis 는 계속 간다 — 부팅 직후 조건은 `g_ms` 를 직접 놓는다) ·
    수신 버퍼 `s_in`. 16차 RAM 실패 표지(`mFailScope/mFailMs`)는 지워진다(실측).
  - 로그 버퍼(LCD 1536 · 시리얼 2048 · 부저 64)가 찬 채로 `lcd_has`/`serial_has` 가 "없다" 를 답하거나 `buzz_count` 를 부르면 그 시험은 **빨강**이다
    (`FAIL saturated log asked` · 18차 — 17차의 경고 줄은 실행당 한 번·runall 에 안 보임·g_log 가 차면 유실이었다). `logs_clear`/`buzz_clear` 가 표지를 내린다.
    `g_serialOut`·`g_lcdLog` 를 직접 읽는 판정은 이 관문 밖이다.
  - 시험 로그(`g_log` 4096B)가 차면 gdb 가 `log_flush` 중단점에서 지금까지를 찍고 버퍼를 다시 쓴다(18차) — 긴 시험도 실측 줄이 전부 보인다. 한 줄이 640B 를
    넘어 잘리면 `!! tlog line cut` 이 요약 앞에 찍힌다(정확히는 **남은 자리**보다 길 때 — 자리는 640~4095B). 하네스 문자열은 .data 라 `t_a4` 의
    RAM 관문(28000B) 여유를 먹는다 — 짧게(19차 뒤 여유 48B).
  - 조용한 잘림은 **빨강**이다(19차): 버튼 스크립트 256자 · `serial_inject` 600B · `serial_queue` 8조각 · dwell 8칸을 넘으면 `FAIL input cut` ·
    `run_loops` 의 loop 가 버튼 대기 한도에 끊기면 `FAIL loop cut`(다 쓴 스크립트는 `buttons_script("")` 로 비울 것). LCD·시리얼 로그에 쓰인 NUL 은
    0x7F 로 적는다(그 뒤가 안 보이던 것). `buttons_at` 은 한 칸이다(다시 부르면 앞 것을 갈아 끼운다). 표지는 `t_sat` 이(dwell 잘림은 빼고 — 그 빌드가 아니다), 관문 넷이 요약에
    닿는 것은 `selfcheck/t_guard.cpp` 가 잠근다. 관문 밖(세지 않는다): 시험이 제 손으로 돌리는 `GUARDED(loop())`·사설 pump · 안 읽힌 입력 위에 다시 부른
    `serial_inject` · 로그 버퍼 직접 읽기.
  - 가짜 리더 칩(18차): `sim_version_seq(a, b)` = 다음 두 번의 VersionReg 읽기 값(콘넥터 떨림) · `sim_reader_power_cycle()` = 모듈 전원 재인가(설정이 리셋값 —
    안테나 OFF 라 다시 초기화하기 전엔 카드가 응답하지 않는다) · `sim_reader_half_init()` = 재초기화가 반만 닿은 칩(안테나 비트만 켜짐) ·
    `g_versionReads` = VersionReg 읽기 횟수. 죽은 버스(0x00·0xFF)는 쓰기를 무시하고 어느 레지스터를 읽어도 그 값이다.
    19차: 카드는 **제품 Initialize 가 쓰는 레지스터 전부**(TMode·TPrescaler·TReload·TxASK·Mode·안테나)가 들어가 있어야 응답한다(값이 다르면 무응답 —
    그 줄을 고치면 가짜도 같이 고친다) · 리셋 직후엔 쓰기를 못 듣는다(소프트 리셋 = CommandReg 의 PowerDown 이 내려갈 때까지 · RST↑ = 38ms) ·
    RST 핀(`g_rc522RstHigh` — `boot()`/`hard_reset()` 은 전원을 켠 직후라 LOW 에서 시작해 하드 리셋 갈래를 탄다) ·
    `sim_reader_lose_first_write()`(첫 쓰기만 빠진 칩) · `g_cfgUnreadable`(설정이 되읽히지 않는 칩) · `g_softResets`(소프트 리셋 시도 수).
    실물과 다른 것: HaltA 는 안테나·버스와 무관하게 듣는다 · 시리얼 송신 시간 0 · 수신 버퍼 600B(실물 511B)·넘침 없음.
  - `hard_reset` 은 `main.cpp` 의 리더 감시 static 여섯(`sReaderDeadStreak` 등)을 되살리지 않지만 `setup()` 이 전부 다시 놓는다.
  - 요약을 찍는 중단점은 `done()` 의 **끝**(`sim_done_stop`)이다 — `done()` 안의 관문 넷(전원 차단이 켜진 채 끝남 · 포화된 로그에 물음 · 입력 잘림 · loop 끊김)이 결과에 닿는다.
    종전 `break done` 은 함수 첫머리라 그 관문이 한 번도 닿지 않았다(18차 · 음성대조 탐침으로 발견). 중단점 함수끼리(`log_flush`·`sim_done_stop`)는
    몸이 달라야 한다 — 같으면 LTO 가 한 주소로 접어 gdb 가 한쪽 명령만 돌린다(요약이 안 찍히고 전량 TIMEOUT).
    `runall.sh` 가 끝에 `selfcheck/t_guard.cpp`(일부러 네 관문에 걸리는 시험 — **빨강이어야** 한다)를 돌려 이것을 지킨다.
    포화 표지의 모서리(LCD·시리얼·부저 각각)는 `t_sat` 이 초록 시험으로 잠근다(19차).
