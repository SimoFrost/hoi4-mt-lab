# HOI4 엔진 분석 01 — 시뮬레이션과 AI
Steam 394360 · 빌드 27391996 · Operation Postern 1.20.2.1 (cd8b) · Windows x64
원본 설치본 hoi4.exe의 SHA-256은 d4584fdaf6593ca08696715c8fb773a87bde28727c92b6b7f796c9b01aab16fe. Steam 배포본과의 무결성 대조는 하지 않았다. 모드와 세이브는 사용하지 않았다.

## 시간 단위 처리
주소는 모두 16진수 RVA다. .pdata의 범위 끝은 제외한다. 코드에서 확인한 이름을 기준으로 기능을 추정했다.

- 1F3890 안의 1F42F3에서 1F55F0을 직접 호출한다. 앞에 Hourly tick on 문자열 참조가 있다.
- 1F55F0–1F68D2에는 gamestate.hourly와 DoCountryHourlyUpdates가 있고 1F6363에서 1EEBB0을 호출한다.
- 1F55F0은 초기화(CInGameIdler::InitData)와 전투 시뮬레이션 관련 코드에서도 호출된다. 일반 플레이의 틱 속도를 계산할 때 이 경로는 분리해야 한다.

아래는 1EEBB0–1EFF1C 안의 코드 배치 순서다. 모든 분기에서 실행되는 순서나 작업 완료 순서를 보장하지 않는다.

|문자열 참조|이름|측정 후보|
|---|---|---|
|1EEC08|preHourlyUpdate|사전 처리|
|1EEE7E|hourly_parallel|병렬 구간 전체|
|1EEE94|countryHourlyUpdateOnlyChangeSafePrivateAndCache|국가별 내부 상태와 캐시|
|1EF2AC|HourlyCountryComponentUpdate|국가 컴포넌트|
|1EFAC4|hourlyUpdateUnits|부대 처리|
|1EFDA6|postHourlyUpdate|사후 처리|

hourly_parallel과 그 다음 표식은 각각 1EEE8B, 1EEEA1에서 255C3A0을 호출한다. 1EF058, 1EF205에서는 255CA80을 호출한다. 중첩 시간 측정으로 해석할 근거가 있어 두 구간 시간을 단순 합산하면 중복될 수 있다. 1EEE49의 메인 스레드 검사 문구도 고려해야 한다. 실제 워커 수와 동기화 비용은 미확인이다.

## AI 호출 경로
|CAICore 표식|함수 시작|공통 처리 함수|콜백|가상 함수 테이블 오프셋|
|---|---|---|---|---|
|HourlyUpdate|20DD7F0|20DE430|20DD5D0|68|
|DailyUpdate|20DD740|20DE430|15C8B04|70|
|WeeklyUpdate|20DDC40|20DE430|20DD5D8|78|
|SubScheduledDailyUpdate|20DD790|20DE620|15C8B04|70|

콜백의 48 8B 01 FF 60 xx는 객체의 가상 함수 테이블을 읽고 해당 오프셋으로 점프한다. 분할 일일 갱신은 일일 갱신과 동일한 콜백을 넘기지만 별도 처리 함수에 추가 인자를 전달한다. 실제 대상 분할 기준은 미확인이다. 시간별 국가 갱신과 AI 경로의 직접 연결도 아직 확정하지 않았다.

## 다음 검증
원본 common/defines/00_defines.lua 12행의 5단계 값은 0.0이다. 2440, 3412, 3518행에는 장비 시장 11일, 해군 목표 7일, 병력 집중 5일 주기가 있다. 이 값만으로 실제 호출 시점은 결정할 수 없다.
같은 무모드 세이브와 DLC 설정에서 5단계로 90일씩 3회 측정한다. 초기 로딩과 자동 저장은 따로 기록한다. 실제 초당 게임 내 시간, 하루 소요 시간 중앙값과 95백분위, 스레드별 CPU 표본과 대기 시간을 비교한다. 부모 구간의 전체 시간과 자식 구간을 제외한 시간을 구분한다. 측정 전에는 병목이나 개선율을 단정할 수 없다.

## 재현
Node.js에서 node trace.cjs 또는 node trace.cjs "게임 폴더\hoi4.exe" 실행. 원본은 읽기만 한다. 첫 표는 문자열, 참조 위치, 함수 시작과 끝을 표시한다. RIP 상대 LEA와 E8 직접 호출의 바이트 패턴을 검색하므로 간접 호출은 빠지며 명령 경계 오탐 가능성이 있다. 다른 빌드에서는 분석을 중단한다.
