# HOI4-MT Lab

Hearts of Iron IV의 후반부 시뮬레이션을 측정하는 비공식 Windows x64 실험판입니다. [YuKiHipper/HOI4-MT](https://github.com/YuKiHipper/HOI4-MT/tree/dc73896c157158a76b43c204e8b90ff6985d9c76) v0.4.0을 기반으로 보급 처리 구간을 측정하고 싱글플레이 5속의 프레임 예산을 비교합니다. Rust 모듈은 대규모 AI 작업 **정렬**만 OpenCL로 처리합니다.

[실험판 다운로드](https://github.com/SimoFrost/hoi4-mt-lab/releases) · [개발 과정](HISTORY.md) · [측정 자료](data/README.md) · [MIT 라이선스](LICENSE)

## Lab 4.2 실험판

[설치와 패치 내역](docs/Lab4.2.md) · [메모리 시험 원자료](evidence/lab4.2/memory.txt)

기본 복구 모드에서는 5속 프레임 예산 실험과 상세 계측을 끕니다. 아래 결과와 설정 설명은 Trial V3 기준입니다.

## Trial V3에서 확인한 결과

i5-12400F와 RTX 5060 한 대에서 관측한 값입니다. 게임 버전, 모드, 지도 상태와 사용자 입력에 따라 달라질 수 있습니다.

| 질문 | 측정 결과 | 근거 |
|---|---|---|
| 5속에서 100ms가 더 빠른가? | 60ms는 초당 0.7787일, 100ms는 0.7853일. 차이가 1% 미만이라 재검증이 필요합니다. | [교차 시험 8회](data/trial-240d/trial.csv) |
| 게임이 12개 논리 프로세서를 활용하는가? | 12개 모두에서 CPU 시간이 관측됐습니다. 고정 설정 150초 동안 게임 CPU는 전체 용량의 30.91%였습니다. 80% 목표에는 미달했습니다. | [스레드별 자료](data/trial-240d/stable/byThread.csv) |
| 보급에서 어떤 구간이 오래 걸리는가? | 666일 세션에서 완성된 133개 측정 묶음 모두에서 같은 두 구간이 1·2위였습니다. 두 구간의 합은 보급 시간의 45.09%입니다. | [전체 순위](data/trial-666d/ranking.csv) |
| GPU가 게임을 가속했는가? | 실제 정렬 묶음은 최대 38개였습니다. 마지막 정기 기록에서 CPU 15,840회, GPU 0회였습니다. | [세션 로그](data/trial-666d/session.log) |

보급 구간은 연속된 병렬 반복문 준비 시점 사이의 경과 시간입니다. 직렬 작업과 동기화 대기도 포함하므로 반복문 본체에 전부 귀속할 수 없습니다. CPU·계측 설정과 게임 날짜가 다른 세션 간 차이는 패치만의 가속률을 입증하지 않습니다.

## Trial V3 설치와 복원

1. 싱글플레이용 별도 저장본으로 시험하세요. 게임과 런처를 종료하고 기존 게임 폴더의 version.dll과 hoi4mt.toml을 다른 폴더에 백업하세요.
2. [Releases](https://github.com/SimoFrost/hoi4-mt-lab/releases)에서 Trial V3를 선택하거나 아래 방법으로 직접 빌드하세요. 직접 빌드한 version.dll과 선택 사항인 hoi4_lpt.dll은 hoi4.exe 옆에 놓습니다. 기존 HOI4-MT와 같은 파일명을 쓰므로 동시 설치할 수 없습니다. 메모리 관리 플러그인과 함께 로드하지 마세요.
3. 처음 설치한다면 [시험 설정](profiles/trial-v3.toml)을 hoi4mt.toml로 복사합니다. 기존 설정은 백업 후 필요한 키만 반영하세요. 12스레드는 이 실험 PC의 자동 탐지 결과입니다.
4. hoi4mt_logs/hoi4mt.log에서 초기화 완료, Scheduler, ProfileLite 및 SpeedTrial 메시지를 확인합니다. 원본에서 이어받은 SupplyProbe v2 표기도 남아 있습니다. 경고, 비정상 종료 또는 버전 불일치가 생기면 게임을 종료하고 이번에 추가한 파일을 치운 뒤 백업을 복원하세요.

게임 업데이트 이후 호환성, 멀티플레이 동기화, 업적 및 세이브 안전성은 보장하지 않습니다. 게임 원본, 세이브와 모드 자산은 배포하지 않습니다.

## Trial V3 시험 설정

[threading]의 allow_smt는 true, worker_threads는 0, spin_microseconds는 20입니다. [phase3]의 speed5_budget_trial을 true로 지정하면 유효한 게임 일수 5일씩 8개 구간을 60/100/100/60/100/60/60/100ms 순으로 비교합니다. 24시간이 아닌 날, 입력 대기·일시정지·모달·2초 이상 공백 등이 감지된 날은 제외합니다. 각 조건에서 네 구간 소요 시간의 중앙값이 짧은 쪽을 적용합니다. 동률이면 60ms입니다.

선택 결과는 hoi4mt_logs/speed5_trial_v3.txt에 저장되며 다음 실행에서 재사용합니다. 직접 지정하려면 speed5_budget_trial을 false로 바꾸고 speed5_frame_budget_ms를 설정하세요. 큰 예산에서는 화면 갱신이 느려질 수 있습니다. 측정 후 enable_hourly_breakdown을 false로 바꾸면 상세 계측 비용을 줄일 수 있습니다.

## 빌드 및 검증

Visual Studio 2022 x64 개발자 콘솔, C++20, CMake 3.24 이상, Git을 사용합니다. 최초 구성은 외부 의존성을 내려받습니다. Rust MSVC 툴체인과 NVIDIA OpenCL 런타임은 GPU 실험에만 필요합니다.

~~~bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel 1
ctest --test-dir build -C Release --output-on-failure
rustc --edition=2021 --crate-type=cdylib -C opt-level=3 -C panic=abort gpu\gpu.rs -o hoi4_lpt.dll
cl /std:c++20 /O2 /EHsc /MT gpu\bench.cpp
cl /std:c++20 /O2 /EHsc /MT gpu\bridge_test.cpp
bench.exe
bridge_test.exe
~~~

게임을 실행하지 않아도 Node.js 20 이상에서 다음 명령으로 주요 집계값을 재계산할 수 있습니다.

~~~sh
node tools/verify-data.cjs
~~~

PowerShell에서 ./tools/Report.ps1 -Log ./data/trial-666d/session.log -Last 6 으로 마지막 6개 완전한 보급 묶음을 확인할 수 있습니다. [합성 벤치마크](evidence/trial-v3/gpu-synthetic.txt)는 GPU 초기화 비용을 제외한 결과입니다.

## 기여와 출처

재현 결과에는 CPU, 게임 버전, 모드 구성, 동일 세이브 여부, 측정 구간과 초당 진행 일수를 적어 주세요. 개인 경로, 접근 토큰, 게임 파일은 올리지 마세요. 원작자의 저작권 표기를 유지하며 프로젝트 코드에는 [MIT](LICENSE), 외부 의존성에는 [각 라이선스](licenses)가 적용됩니다. Paradox 또는 원작자의 공식 배포판이 아닙니다.
