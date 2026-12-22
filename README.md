# C++ Zero-Allocation Multi-threaded Sensor Engine

런타임 동적 메모리 할당(`new`, `malloc`)을 원천 차단하고, 고정 크기 링버퍼(Ring Buffer)와 멀티스레드 동기화를 통해 실시간 센서 데이터를 저지연(Low-Latency)으로 수집·분석하는 C++17 엔진입니다.

---

## 1. 프로젝트 동기 (Why Zero-Allocation?)

자율주행, 로보틱스, 임베디드 및 고성능 서버 환경에서는 초당 수백~수천 건의 센서 데이터가 유입됩니다. 이때 일반적인 동적 컨테이너(`std::vector`, `std::queue`)를 사용하면 다음과 같은 문제가 발생합니다.

* **지연 시간 스파이크(Latency Spike):** OS 커널에 메모리를 할당·해제하는 과정은 실행 시간을 예측하기 어렵습니다.
* **메모리 단편화(Memory Fragmentation):** 장시간 가동 시 힙(Heap) 메모리가 조각나 시스템 안정성이 저하됩니다.

이를 해결하기 위해 **프로그램 시작 시 고정된 메모리를 단 한 번만 확보(`std::array`)**하고, 런타임 중 단 1바이트의 동적 할당 없이 데이터를 순환 처리하도록 설계했습니다.

---

## 2. 시스템 아키텍처

```mermaid
flowchart LR
    P["Producer Thread\n(1,000 samples / Burst Input)"]
    RB["Fixed-Size RingBuffer\n(std::array, Size 100)\nMutex + Condition Variable"]
    C["Consumer Thread\n(5-Window Moving Avg\n& Overheat Detection >= 80°C)"]
    M["Latency Metrics\n(std::chrono::steady_clock)"]

    P -- "push() + notify_one()" --> RB
    RB -- "wait() + pop()" --> C
    C --> M
```

### 핵심 구현 요소
* **고정 크기 링버퍼 (`RingBuffer`):** `std::array`와 모듈러 연산(`(idx + 1) % BUFFER_SIZE`)만으로 $O(1)$ 시간 복잡도의 순환 입출력을 구현해 런타임 동적 할당 0회를 달성했습니다.
* **스레드 안전성 및 CPU 최적화:** `std::mutex`로 임계 구역(Critical Section)의 경쟁 상태(Race Condition)를 방지하고, `std::condition_variable`의 조건부 대기(`wait` + 람다 조건식)를 적용해 Busy Waiting 없이 유휴 CPU 점유율을 최소화했습니다.
* **실시간 이동평균 및 이상 탐지:** 소비자 스레드 내부의 이동평균 윈도우(최근 5건) 역시 고정 배열로 구현했으며, 80°C 이상 과열 데이터를 즉시 탐지합니다.

---

## 3. 성능 벤치마크 결과

### 테스트 환경
* **컴파일 옵션:** `g++ -std=c++17 -O2 -pthread` (Windows / MinGW)
* **시나리오:** 10건 연속 버스트(Burst) 전송 후 1ms 대기 패턴으로 총 1,000건 스트레스 테스트 수행
* **계측 기준:** `std::chrono::steady_clock` 기반 End-to-End 처리 지연 시간 (데이터 생성 직전 ~ 이동평균·이상 판별 완료 직후, `std::cout` I/O 제외)

### 측정 요약

| 측정 항목 | 결과 |
|---|---|
| 총 전송 / 정상 처리 건수 | 1,000 건 / 1,000 건 |
| 데이터 유실률 (Drop Rate) | **0.00%** (0건 유실) |
| 평균 지연 시간 (Avg Latency) | **43.84 us** |
| 최소 / 최대 지연 시간 (Min / Max) | **1 us / 611 us** |
| 런타임 동적 메모리 할당 | **0 회** (Zero-Allocation) |

![Benchmark Result](./benchmark.png)

---

## 4. 트러블슈팅 및 한계점 분석

### 측정 결과 분석: 왜 최소 1 us 엔진이 최대 611 us까지 튀었을까?
순수 링버퍼 및 이동평균 연산은 최소 `1 us` 수준으로 동작했으나, 최악 지연 시간(Tail Latency)이 `611 us`까지 발생하는 현상을 확인했습니다. 원인은 두 가지로 분석됩니다.

1. **범용 OS 스케줄러의 지터(Jitter):** RTOS가 아닌 범용 OS(Windows) 환경에서 `cv_.wait()`로 절전 상태에 들어간 소비자 스레드가 다시 CPU를 할당받기까지 OS 스케줄링 지연이 개입합니다.
2. **동기식 콘솔 I/O 블로킹:** 과열 탐지 시 소비자 스레드 내부에서 직접 `std::cout`을 호출하면, 느린 콘솔 출력이 끝날 때까지 버퍼 내 후속 버스트 데이터의 소비가 밀리게 됩니다.

### 향후 개선 방향 (Next Steps)
* **로깅 파이프라인 분리:** 이상 탐지 스레드에서 콘솔 출력을 제거하고 비동기 로깅 전용 스레드로 분리해 Tail Latency를 단축할 수 있습니다.
* **Lock-Free SPSC 링버퍼 전환:** 단일 생산자·단일 소비자(SPSC) 구조의 특성을 살려 `std::mutex` 대신 `std::atomic` 기반 Lock-Free 구조로 전환하면 컨텍스트 스위칭 오버헤드를 추가로 제거할 수 있습니다.

---

## 5. 빌드 및 실행 방법

```bash
# 컴파일 (C++17, O2 최적화, 멀티스레드 활성화)
g++ -std=c++17 -O2 -pthread main.cpp -o engine

# 실행 (Windows PowerShell)
./engine
```
