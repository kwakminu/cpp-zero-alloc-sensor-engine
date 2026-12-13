#include <iostream>
#include <array>
#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <random>
#include <iomanip>
#include <windows.h>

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

// [일꾼 1: 생산자 스레드] 10ms 주기로 가상 센서 데이터 생성
void producer_task(RingBuffer& rb, int total_samples) {
    std::mt19937 gen(42);
    std::uniform_real_distribution<> normal_temp(22.0, 28.0);
    std::uniform_real_distribution<> spike_temp(85.0, 105.0);

    for (int i = 1; i <= total_samples; ++i) {
        double temp = (i % 10 == 0) ? spike_temp(gen) : normal_temp(gen);

        SensorData data{i, temp, std::chrono::steady_clock::now()};

        if (!rb.push(data)) {
            std::cout << "[경고] 버퍼 가득 참! 데이터 유실 ID: " << i << "\n";
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    rb.stop();
}

// [일꾼 2: 소비자 스레드] 실시간 이동평균 계산 및 이상 탐지
void consumer_task(RingBuffer& rb) {
    constexpr size_t WINDOW_SIZE = 5;
    std::array<double, WINDOW_SIZE> window{}; // 최근 5개 온도 저장용 (Zero-Alloc)
    size_t win_idx = 0;
    size_t win_count = 0;

    SensorData data;
    while (rb.pop(data)) {
        //          1) window의 win_idx 칸에 현재 온도(data.temperature)를 저장
        //          2) win_idx를 0~4 사이에서 회전시키기 (% WINDOW_SIZE 활용)
        window[win_idx] = data.temperature;
        win_idx = (win_idx + 1) % WINDOW_SIZE;
        if (win_count < WINDOW_SIZE) {
            win_count++;
        }

        double sum = 0.0;
        for (size_t i = 0; i < win_count; ++i) sum += window[i];
        double moving_avg = sum / win_count;

        std::cout << std::fixed << std::setprecision(1);
        if (data.temperature >= 80.0) {
            std::cout << "🚨 [이상 과열 감지!] ID: " << std::setw(2) << data.id
                      << " | 현재 온도: " << data.temperature << "°C"
                      << " | 최근 5개 평균: " << moving_avg << "°C\n";
        } else if (data.id % 5 == 0) {
            std::cout << "✅ [정상 수집 중]   ID: " << std::setw(2) << data.id
                      << " | 현재 온도: " << data.temperature << "°C"
                      << " | 최근 5개 평균: " << moving_avg << "°C\n";
        }
    }
}

int main() {
    SetConsoleOutputCP(65001);

    RingBuffer rb;
    int total_samples = 50;

    std::cout << "=== [3단계] 멀티스레드 센서 수집 및 이상 탐지 엔진 가동 ===\n\n";

    std::thread producer(producer_task, std::ref(rb), total_samples);
    std::thread consumer(consumer_task, std::ref(rb));

    producer.join();
    consumer.join();

    std::cout << "\n=== 모든 데이터 처리 완료 ===\n";
    return 0;
}