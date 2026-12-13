#include <iostream>
#include <array>
#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <random>
#include <iomanip>
#include <windows.h>
#include <algorithm>
#include <limits>

// 센서 데이터 한 건을 담을 구조체
struct SensorData {
    int id;                                             // 데이터 번호
    double temperature;                                 // 측정된 온도
    std::chrono::steady_clock::time_point timestamp;    //생성된 정확한 시각
};


constexpr size_t BUFFER_SIZE = 100;

class RingBuffer {
    private :
        std::array<SensorData, BUFFER_SIZE> buffer_; // 처음에 딱 고정된 메모리 공간
        size_t head_ = 0; // 데이터를 꺼낼 위치
        size_t tail_ = 0; // 데이터를 넣을 위치
        size_t count_ = 0; // 현재 들어있는 데이터 개수

        std::mutex mtx_;                // 자물쇠
        std::condition_variable cv_;    // 초인종
        bool is_running_ = true;        // 엔진 작동 여부
    
    public :
        // [생산자용] 자물쇠를 잠그고 데이터를 넣은 뒤 초인종 누르기 
        bool push(const SensorData& data){
            std::unique_lock<std::mutex> lock(mtx_); // 1. 문 잠그기 (함수 끝나면 자동 해제)

            if (count_ == BUFFER_SIZE) {
                return false; // 버퍼가 꽉 참
            }
            buffer_[tail_] = data;
            tail_ = (tail_ + 1) % BUFFER_SIZE; // 끝에 닿으면 다시 0번으로 회전
            count_++;

            cv_.notify_one(); // 2. 데이터가 들어왔다고 하고 자고 있는 소비자 일꾼 꺠우기  
            return true;          
        }

        // [소비자용] 데이터가 들어올 때까지 자다가, 초인종이 울리면 꺼내가기
        bool pop(SensorData& out_data) {
            std::unique_lock<std::mutex> lock(mtx_); // 1. 문 잠그기

            // 2. 데이터가 0개면 자물쇠를 잠시 풀고 초인종이 울릴 때까지 대기(Sleep)
            cv_.wait(lock, [this]() { return count_ > 0 || !is_running_;});

            if (count_ == 0 && !is_running_) {
                return false; // 작업 종료 신호가 오고 남은 데이터도 없으면 퇴근
            }

            out_data = buffer_[head_];
            head_ = (head_ + 1) % BUFFER_SIZE; // 끝에 닿으면 다시 0번으로 회전!
            count_--;
            return true; 
        }

        // 모든 데이터 생성이 끝났을 때 소비자 일꾼에게 퇴근하라고 알려주는 함수
        void stop() {
            std::unique_lock<std::mutex> lock(mtx_);
            is_running_ = false;
            cv_.notify_all(); // 자고 있는 일꾼 모두 깨워서 퇴근시키기 
        }
};

struct Metrics {
    size_t processed_count = 0;                                       // 정상 처리된 데이터 수
    long long total_latency_us = 0;                                   // 평균 계산용 총 지연 시간 합계
    long long min_latency_us = std::numeric_limits<long long>::max(); // 최소 지연 시간 (아주 큰 값으로 초기화)
    long long max_latency_us = 0;                                     // 최대 지연 시간 (최악의 지연 추적)
};

// [일꾼 1: 생산자 스레드]
void producer_task(RingBuffer& rb, int total_samples, size_t& dropped_count) {
    std::mt19937 gen(42);
    std::uniform_real_distribution<> normal_temp(22.0, 28.0);
    std::uniform_real_distribution<> spike_temp(85.0, 105.0);

    for (int i = 1; i <= total_samples; ++i) {
        // 1,000건 중 화면이 지저분해지지 않게 200건마다 과열 주입 (총 5회)
        double temp = (i % 200 == 0) ? spike_temp(gen) : normal_temp(gen);

        // 버퍼에 넣기 '직전'에 현재 시각(스톱워치 시작)을 찍습니다.
        SensorData data{i, temp, std::chrono::steady_clock::now()};

        // 버퍼가 꽉 차서 넣지 못하면 유실 횟수를 1 올립니다.
        if (!rb.push(data)) {
            dropped_count++;
        }

        // 10건씩 빠르게 몰아넣고 1ms만 쉬며 고속 센서 환경을 재현합니다.
        if (i % 10 == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    rb.stop();
}

// [일꾼 2: 소비자 스레드] 실시간 이동평균 계산 및 이상 탐지
void consumer_task(RingBuffer& rb, Metrics& metrics) {
    constexpr size_t WINDOW_SIZE = 5;
    std::array<double, WINDOW_SIZE> window{};
    size_t win_idx = 0;
    size_t win_count = 0;

    SensorData data;
    while (rb.pop(data)) {
        // 이동평균 계산 및 이상 여부 판별
        window[win_idx] = data.temperature;
        win_idx = (win_idx + 1) % WINDOW_SIZE;
        if (win_count < WINDOW_SIZE) win_count++;

        double sum = 0.0;
        for (size_t i = 0; i < win_count; ++i) sum += window[i];
        double moving_avg = sum / win_count;
        bool is_anomaly = (data.temperature >= 80.0);

        // 화면 출력(std::cout) 전에 스톱워치를 멈추고
        // (현재 시각 - 생성 시각)을 마이크로초(us)로 변환
        auto now = std::chrono::steady_clock::now();
        long long latency_us = std::chrono::duration_cast<std::chrono::microseconds>(now - data.timestamp).count();

        // 성적표(metrics)에 처리 건수, 합계, 최소/최대 지연 시간 누적
        metrics.processed_count++;
        metrics.total_latency_us += latency_us;
        metrics.min_latency_us = std::min(metrics.min_latency_us, latency_us);
        metrics.max_latency_us = std::max(metrics.max_latency_us, latency_us);

        // 이상 과열일 때만 화면에 로그 + 개별 처리 속도 출력
        if (is_anomaly) {
            std::cout << std::fixed << std::setprecision(1);
            std::cout<< "[이상 과열 감지!] ID: " << std::setw(4) << data.id
                     << " | 온도: " << data.temperature << "°C"
                     << " | 평균: " << moving_avg << "°C"
                     << " | 지연: " << latency_us << " us\n";
        }
    }
}

int main() {
    SetConsoleOutputCP(65001);

    RingBuffer rb;
    const int total_samples = 1000; // 총 1,000건 스트레스 테스트
    size_t dropped_count = 0;       // 생산자 전용 유실 카운터
    Metrics metrics;                // 소비자 전용 성능 성적표

    std::cout << "=== [4단계] Zero-Alloc 센서 엔진 벤치마크 시작 (" << total_samples << "건) ===\n\n";

    // 원본 변수를 넘겨야 하므로 std::ref()로 감싸서 전달
    std::thread producer(producer_task, std::ref(rb), total_samples, std::ref(dropped_count));
    std::thread consumer(consumer_task, std::ref(rb), std::ref(metrics));

    producer.join();
    consumer.join();

    // 최종 통계 계산
    double avg_latency = (metrics.processed_count > 0)
        ? static_cast<double>(metrics.total_latency_us) / metrics.processed_count
        : 0.0;
    double drop_rate = static_cast<double>(dropped_count) / total_samples * 100.0;

    std::cout << "\n================ [최종 성능 벤치마크 리포트] ================\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  • 총 전송 데이터   : " << total_samples << " 건\n";
    std::cout << "  • 정상 처리 데이터 : " << metrics.processed_count << " 건\n";
    std::cout << "  • 데이터 유실률    : " << drop_rate << " % (" << dropped_count << " 건 유실)\n";
    std::cout << "  • 평균 지연 시간   : " << avg_latency << " us\n";
    std::cout << "  • 최소 / 최대 지연 : " << metrics.min_latency_us << " us / " << metrics.max_latency_us << " us\n";
    std::cout << "  • 런타임 동적 할당 : 0 회 (Fixed-size RingBuffer)\n";
    std::cout << "=============================================================\n";

    return 0;
}