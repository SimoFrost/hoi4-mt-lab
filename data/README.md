# 측정 자료 읽는 법

이 저장소는 실험 중 확보한 로그와 CSV를 담고 있습니다. 설치 경로는 GAME_DIR로 대체했습니다. 스레드 번호는 해당 실행에서만 유효합니다.

| 폴더 | 범위 |
|---|---|
| [hourmodel-v1](hourmodel-v1/session.log) | 초기 시간대 예측 시험 종료 로그 |
| [supplyprobe-180d](supplyprobe-180d/README.ko.txt) | 6스레드 대상 세션 첫 180일과 72초 CPU 표본 |
| [supplyprobe-378d](supplyprobe-378d/README.ko.txt) | 위 세션의 종료 시점과 후반부 180초 스레드 표본 |
| [trial-240d](trial-240d/README.ko.md) | 12스레드 대상 세션 첫 240일, 교차 시험, 105초 및 150초 스레드 표본 |
| [trial-666d](trial-666d/session.log) | 같은 세션의 종료 로그. 30일 단위 기록 22개와 보급 120회 단위 기록 133개 |

180일과 378일은 중복되며, 240일과 666일도 중복됩니다. 합산하지 마세요. CPU 표본은 세션 전체가 아닌 일부 구간입니다. trial-666d의 metrics.csv는 660일까지의 정기 누적값이고 666일 최종 통계는 session.log의 METRICS:FINAL에 있습니다. 보급 측정 구간과 날짜 경계는 정확히 일치하지 않습니다. 첫 240일 Wall은 1,271.22ms/day, 666일 누적 Wall은 1,185.57ms/day였습니다. 이는 2초 이상 틱 공백을 제외한 플러그인 지표입니다.

[검증 코드](../tools/verify-data.cjs)는 각 묶음의 항목 수와 상위 두 구간, 교차 시험 중앙값, CPU 사용률을 확인합니다. 표본·집계 파일은 별도 설명이 없는 한 로그에 표시된 현지 시각을 사용합니다.
