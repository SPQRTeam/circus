#pragma once

#include <dlfcn.h>

#include <fstream>
#include <sstream>
#include <string>

namespace spqr {

// Load of the machine for the tool bar: CPU and RAM from /proc, GPU and VRAM from NVIDIA's NVML, loaded at
// run time so that circus does not depend on it (no NVIDIA driver: no GPU load nor VRAM).
class SystemMonitor {
    public:
        SystemMonitor() {
            if (void* nvml = dlopen("libnvidia-ml.so.1", RTLD_LAZY)) {
                using Init = int (*)();
                using GetHandle = int (*)(unsigned int, void**);
                auto init = reinterpret_cast<Init>(dlsym(nvml, "nvmlInit_v2"));
                auto getHandle = reinterpret_cast<GetHandle>(dlsym(nvml, "nvmlDeviceGetHandleByIndex_v2"));
                getUtilization_ = reinterpret_cast<GetUtilization>(dlsym(nvml, "nvmlDeviceGetUtilizationRates"));
                getMemory_ = reinterpret_cast<GetMemory>(dlsym(nvml, "nvmlDeviceGetMemoryInfo"));
                if (!init || !getHandle || !getUtilization_ || !getMemory_ || init() != 0 || getHandle(0, &gpu_) != 0)
                    gpu_ = nullptr;
            }
            cpuPercent();  // first sample, so that the next call gives the load since now
        }

        /// CPU load of the whole machine since the previous call, in percent.
        double cpuPercent() {
            std::ifstream stat("/proc/stat");
            std::string cpu;
            unsigned long long user, nice, system, idle, iowait, irq, softirq, steal;
            stat >> cpu >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal;
            const unsigned long long idleTime = idle + iowait;
            const unsigned long long total = user + nice + system + idleTime + irq + softirq + steal;
            const double busy = total > lastTotal_ ? 100.0 * (1.0 - double(idleTime - lastIdle_) / double(total - lastTotal_)) : 0.0;
            lastTotal_ = total;
            lastIdle_ = idleTime;
            return busy;
        }

        /// Utilization of the first NVIDIA GPU in percent, or -1 if it cannot be read.
        int gpuPercent() const {
            Utilization utilization{};
            return gpu_ && getUtilization_(gpu_, &utilization) == 0 ? static_cast<int>(utilization.gpu) : -1;
        }

        /// Used and total memory of the first NVIDIA GPU, in GiB. False if it cannot be read.
        bool vram(double& usedGiB, double& totalGiB) const {
            Memory memory{};
            if (!gpu_ || getMemory_(gpu_, &memory) != 0)
                return false;
            usedGiB = memory.used / (1024.0 * 1024.0 * 1024.0);
            totalGiB = memory.total / (1024.0 * 1024.0 * 1024.0);
            return true;
        }

        /// Used and total RAM of the machine, in GiB.
        void ram(double& usedGiB, double& totalGiB) const {
            std::ifstream meminfo("/proc/meminfo");
            std::string line;
            double totalKiB = 0.0, availableKiB = 0.0;
            while (std::getline(meminfo, line)) {
                std::istringstream fields(line);
                std::string key;
                double value;
                fields >> key >> value;
                if (key == "MemTotal:")
                    totalKiB = value;
                else if (key == "MemAvailable:")
                    availableKiB = value;
            }
            totalGiB = totalKiB / (1024.0 * 1024.0);
            usedGiB = (totalKiB - availableKiB) / (1024.0 * 1024.0);
        }

    private:
        struct Utilization {  // nvmlUtilization_t
                unsigned int gpu;
                unsigned int memory;
        };
        struct Memory {  // nvmlMemory_t
                unsigned long long total;
                unsigned long long free;
                unsigned long long used;
        };
        using GetUtilization = int (*)(void*, Utilization*);
        using GetMemory = int (*)(void*, Memory*);

        void* gpu_ = nullptr;
        GetUtilization getUtilization_ = nullptr;
        GetMemory getMemory_ = nullptr;
        unsigned long long lastTotal_ = 0;
        unsigned long long lastIdle_ = 0;
};

}  // namespace spqr
