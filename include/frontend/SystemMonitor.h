#pragma once

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace spqr {

// Load of circus and of the robots it runs, for the tool bar: circus' own process plus the processes of the robots'
// containers. CPU and RAM come from /proc and from the containers' cgroups, GPU and VRAM from NVIDIA's NVML, loaded at
// run time so that circus does not depend on it (no NVIDIA driver: no GPU load nor VRAM).
class SystemMonitor {
    public:
        struct Usage {
                double cpuPercent = 0.0;  // of the whole machine
                double ramGiB = 0.0;
                double ramTotalGiB = 0.0;  // of the machine
                int gpuPercent = -1;       // -1: no GPU to read
                double vramGiB = 0.0;
                double vramTotalGiB = 0.0;
        };

        SystemMonitor() {
            if (void* nvml = dlopen("libnvidia-ml.so.1", RTLD_LAZY)) {
                using Init = int (*)();
                using GetHandle = int (*)(unsigned int, void**);
                auto init = reinterpret_cast<Init>(dlsym(nvml, "nvmlInit_v2"));
                auto getHandle = reinterpret_cast<GetHandle>(dlsym(nvml, "nvmlDeviceGetHandleByIndex_v2"));
                getMemory_ = reinterpret_cast<GetMemory>(dlsym(nvml, "nvmlDeviceGetMemoryInfo"));
                getComputeProcesses_ = reinterpret_cast<GetProcesses>(dlsym(nvml, "nvmlDeviceGetComputeRunningProcesses_v3"));
                getGraphicsProcesses_ = reinterpret_cast<GetProcesses>(dlsym(nvml, "nvmlDeviceGetGraphicsRunningProcesses_v3"));
                getUtilization_ = reinterpret_cast<GetUtilization>(dlsym(nvml, "nvmlDeviceGetProcessUtilization"));
                if (!init || !getHandle || !getMemory_ || !getComputeProcesses_ || !getGraphicsProcesses_ || !getUtilization_ || init() != 0
                    || getHandle(0, &gpu_) != 0)
                    gpu_ = nullptr;
            }
        }

        /**
         * @brief Usage by circus and by the robots' containers.
         * @param containerIds Docker ids of the robots' containers.
         * @return CPU and GPU load since the previous call, RAM and VRAM now.
         */
        Usage sample(const std::vector<std::string>& containerIds) {
            Usage usage;
            std::set<unsigned int> pids{static_cast<unsigned int>(getpid())};

            // CPU time [s] and RAM [KiB] of every source: circus' process, then each container's cgroup
            std::map<std::string, double> cpuSeconds{{"circus", circusCpuSeconds()}};
            double ramKiB = statusField("/proc/self/status", "VmRSS:");
            for (const std::string& id : containerIds) {
                const std::filesystem::path cgroup = cgroupOf(id);
                if (cgroup.empty())
                    continue;
                cpuSeconds[id] = statusField(cgroup / "cpu.stat", "usage_usec") / 1e6;
                // As docker stats: the page cache it can drop does not count
                ramKiB += (fileNumber(cgroup / "memory.current") - statusField(cgroup / "memory.stat", "inactive_file")) / 1024.0;
                for (const auto& entry : std::filesystem::recursive_directory_iterator(cgroup))
                    if (entry.path().filename() == "cgroup.procs") {
                        std::ifstream procs(entry.path());
                        for (unsigned int pid; procs >> pid;)
                            pids.insert(pid);
                    }
            }

            // Only sources already seen last time: one that just appeared would count all its past at once
            const auto now = std::chrono::steady_clock::now();
            const double wall = std::chrono::duration<double>(now - lastSample_).count();
            double busy = 0.0;
            for (const auto& [source, seconds] : cpuSeconds)
                if (lastCpuSeconds_.count(source))
                    busy += std::max(0.0, seconds - lastCpuSeconds_[source]);
            if (!lastCpuSeconds_.empty() && wall > 0.0)
                usage.cpuPercent = 100.0 * busy / (wall * std::max(1u, std::thread::hardware_concurrency()));
            lastCpuSeconds_ = cpuSeconds;
            lastSample_ = now;

            usage.ramGiB = ramKiB / (1024.0 * 1024.0);
            usage.ramTotalGiB = statusField("/proc/meminfo", "MemTotal:") / (1024.0 * 1024.0);
            if (gpu_)
                sampleGpu(pids, usage);
            return usage;
        }

    private:
        struct Memory {  // nvmlMemory_t
                unsigned long long total;
                unsigned long long free;
                unsigned long long used;
        };
        struct ProcessInfo {  // nvmlProcessInfo_t
                unsigned int pid;
                unsigned long long usedGpuMemory;
                unsigned int gpuInstanceId;
                unsigned int computeInstanceId;
        };
        struct UtilizationSample {  // nvmlProcessUtilizationSample_t
                unsigned int pid;
                unsigned long long timeStamp;
                unsigned int smUtil;
                unsigned int memUtil;
                unsigned int encUtil;
                unsigned int decUtil;
        };
        using GetMemory = int (*)(void*, Memory*);
        using GetProcesses = int (*)(void*, unsigned int*, ProcessInfo*);
        using GetUtilization = int (*)(void*, UtilizationSample*, unsigned int*, unsigned long long);

        /// VRAM of pids now and their GPU load since the previous call.
        void sampleGpu(const std::set<unsigned int>& pids, Usage& usage) {
            Memory memory{};
            if (getMemory_(gpu_, &memory) == 0)
                usage.vramTotalGiB = memory.total / (1024.0 * 1024.0 * 1024.0);

            // A process that both renders and computes is in both lists, with the same memory
            std::map<unsigned int, unsigned long long> vram;
            for (GetProcesses get : {getComputeProcesses_, getGraphicsProcesses_}) {
                ProcessInfo infos[256];
                unsigned int count = 256;
                if (get(gpu_, &count, infos) == 0)
                    for (unsigned int i = 0; i < count; ++i)
                        if (pids.count(infos[i].pid))
                            vram[infos[i].pid] = std::max(vram[infos[i].pid], infos[i].usedGpuMemory);
            }
            for (const auto& [pid, bytes] : vram)
                usage.vramGiB += bytes / (1024.0 * 1024.0 * 1024.0);

            // The latest sample of each process since the previous call; none when the GPU was idle
            std::vector<UtilizationSample> samples(512);
            unsigned int count = samples.size();
            std::map<unsigned int, UtilizationSample> latest;
            if (getUtilization_(gpu_, samples.data(), &count, lastGpuTimeStamp_) == 0)
                for (unsigned int i = 0; i < count; ++i) {
                    const UtilizationSample& s = samples[i];
                    lastGpuTimeStamp_ = std::max(lastGpuTimeStamp_, s.timeStamp);
                    if (pids.count(s.pid) && s.timeStamp >= latest[s.pid].timeStamp)
                        latest[s.pid] = s;
                }
            usage.gpuPercent = 0;
            for (const auto& [pid, s] : latest)
                usage.gpuPercent += s.smUtil;
            usage.gpuPercent = std::min(usage.gpuPercent, 100);
        }

        /// The cgroup of a container (systemd or cgroupfs driver of cgroup v2), or empty if there is none.
        static std::filesystem::path cgroupOf(const std::string& id) {
            for (const std::filesystem::path path : {"/sys/fs/cgroup/system.slice/docker-" + id + ".scope", "/sys/fs/cgroup/docker/" + id})
                if (std::filesystem::exists(path))
                    return path;
            return {};
        }

        /// CPU time of circus' process (user and system), in seconds.
        static double circusCpuSeconds() {
            std::ifstream stat("/proc/self/stat");
            std::string line;
            std::getline(stat, line);
            // Fields after the name, which ends with the last ')': state is the 3rd field, utime and stime the 14th and 15th
            std::istringstream fields(line.substr(line.rfind(')') + 2));
            std::string field;
            double utime = 0.0, stime = 0.0;
            for (int i = 3; i <= 15 && fields >> field; ++i) {
                if (i == 14)
                    utime = std::stod(field);
                else if (i == 15)
                    stime = std::stod(field);
            }
            return (utime + stime) / sysconf(_SC_CLK_TCK);
        }

        /// The number after key in a "key value" file, 0 if missing.
        static double statusField(const std::filesystem::path& file, const std::string& key) {
            std::ifstream in(file);
            std::string line, name;
            double value;
            while (std::getline(in, line))
                if (std::istringstream fields(line); fields >> name >> value && name == key)
                    return value;
            return 0.0;
        }

        /// The number in a one-number file, 0 if missing.
        static double fileNumber(const std::filesystem::path& file) {
            std::ifstream in(file);
            double value = 0.0;
            in >> value;
            return value;
        }

        void* gpu_ = nullptr;
        GetMemory getMemory_ = nullptr;
        GetProcesses getComputeProcesses_ = nullptr;
        GetProcesses getGraphicsProcesses_ = nullptr;
        GetUtilization getUtilization_ = nullptr;
        unsigned long long lastGpuTimeStamp_ = 0;
        std::map<std::string, double> lastCpuSeconds_;
        std::chrono::steady_clock::time_point lastSample_;
};

}  // namespace spqr
