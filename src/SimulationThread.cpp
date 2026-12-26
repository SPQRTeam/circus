#include "SimulationThread.h"

#include <stdexcept>

#include "RobotManager.h"
#include "sensors/Camera.h"

namespace spqr {

SimulationThread::SimulationThread(MujocoContext& mujContext, const std::vector<std::unique_ptr<Plugin>>& plugins)
    : mujContext_(mujContext),
      model_(mujContext.model),
      data_(mujContext.data),
      dataMutex_(mujContext.mutex),
      plugins_(plugins),
      running_(true),
      paused_(false) {
    RobotManager::instance().setAreAllRobotsReadyCallback([this]() { emit allRobotsReadySignal(); });
}

/*
//  SimulationThread IDEA
    mj_step1();
    applyCommands();
    mj_step2();
    update();
    // ogni N step (per matchare ~100Hz):
    for each robot:
        send(state)       // non-blocking
        recv(torques)     // bloccante o con timeout
*/

void SimulationThread::run() {
    if (!model_)
        throw std::runtime_error("Cannot start simulation without mujoco model");

    // Qui viene spiegato il funzionamento del ciclo di simulazione, poiché si deve interfacciare
    // con il framework e con la sua frequenza di update (del nodo Brain)
    // Parametri:
    //      kControlDecimation  = numero di step da eseguire per ogni comando desiderato che arriva dal framework (posizione dei giunti desiderata)
    //      kTimestepPolicy     = tempo (in secondi) corrispondente alla frequenza del nodo Brain del framework
    //                            (al momento 0.02 perché ho settato la frequenza di update del nodo Brain a 50Hz, quindi 1/50 = 0.02)
    //      sim_dt              = dt di quanto viene incrementata la simulazione ogni volta che viene chiamato mj_step (viene preso da SceneParser)
    //
    // Parametri del framework:
    //      POLICY_DT           = quanto viene aumentata la fase del gait ogni volta che viene pubblicato un comando (vale per le policy custom,
    //                            e sarebbe buona pratica essere uguale "kTimestepPolicy", ma possono anche differire. La consequenza sarebbe una
    //                            simulazione più lenta della realtà). Si trova al momento in Locomotion.h
    //
    // L'idea del funzionamento è la seguente:
    // per ogni comando desiderato (che rappresenta la posizione desiderata dei giunti), l'idea è che quel comando verrà applicato più di una volta.
    // In particolare, lo applicheremo "kControlDecimation" volte, e deve valere la relazione per cui:
    //      POLICY_DT = kControlDecimation * sim_dt
    // In questo modo, ogni volta che applichiamo un comando ad alto livello, teniamo conto che l'avanzamento totale della simulazione sarà di
    // "POLICY_DT".
    //
    // Invece, ogni iterazione del ciclo interno "kControlDecimation" trasforma i comandi ad alto livello in torques a basso livello da dover
    // applicare alla simulazione per farla avanzare di un solo "sim_dt". Quando questi comandi sono stati applicati e la simulazione è avanzata,
    // il nuovo stato della simulazione deve essere inviato per poter calcolare i nuovi comandi a basso livello (i.e. "sendStateMessages"), e questi
    // devono poter essere ricevuti (i.e. "receiveCommandMessages").
    // In pratica, il loop "for" funziona come se ci fosse un PID ad alta frequenza che calcola le torques a partire dalle joints desiderate e dai
    // joint states attuali.
    //
    // Una volta terminati tutti i "kControlDecimation" steps, addormenta il thread finché il nodo di Brain non è pronto a mandare un
    // nuovo comando desiderato.
    //
    // N.B.1:  in questa pipeline, è molto importante che il tempo di computazione dei "kControlDecimation" steps sia inferiore a "kTimestepPolicy",
    //        perché altrimenti il nodo di Brain manda un nuovo comando desiderato mentre si sta ancora aggiornando la simulazione con il comando
    //        desiderato precedente.
    //
    // N.B.2: POLICY_DT e kTimestepPolicy possono potenzialmente differire, il che significa che ogni volta che il nodo di Brain invia un comando
    //        desiderato (cioè ogni "kTimestepPolicy" secondi), il comando è quello giusto per far avanzare la simulazione di "POLICY_DT" secondi
    //
    // N.B.3: il bottleneck al momento sembra essere sendStateMessages+receiveCommandMessages; aumentando il numero di kControlDecimation steps,
    //        ovviamente il sistema rallenta. Quello che non deve succedere è quello spiegato in N.B.1
    //
    // NOTE: con la shm funziona più o meno in real-time. Usando la socket, conviene impostare il seguente profilo al momento:
    //              constexpr int kControlDecimation = 5;
    //              constexpr double kTimestepPolicy = 0.2;
    //              timestep (in SceneParser) = 0.004;
    //              update_rate (nodo Brain)= 5;

    double sim_dt = model_->opt.timestep;
    int64_t frameTick = -1;  // of the cameras' last frames: the simulation time in frames

    // Pipelined: the robots have a state they have not answered yet. Not before the first step: AppWindow waited for
    // their answers to the state they got when they connected.
    bool answersDue = false;

    using clock = std::chrono::steady_clock;
    auto next_step_time = clock::now();
    while (running_) {
        if (!paused_) {
            // DEBUG
            // auto stepsStart = clock::now();

            for (int i = 0; i < kControlDecimation; ++i) {
                {
                    // The step and the state it publishes; not the waits for the robots' torques,
                    // which would stall the GUI for as long as the robots take to answer.
                    std::unique_lock<std::mutex> lock(dataMutex_);
                    mj_step1(model_, data_);
                    RobotManager::instance().applyCommands();
                    mj_step2(model_, data_);
                    mujContext_.applyHeld();  // a robot held by the mouse ignores its own motors
                    RobotManager::instance().update();
                    for (const std::unique_ptr<Plugin>& plugin : plugins_)
                        plugin->step();

                    std::memset(data_->xfrc_applied, 0, model_->nbody * 6 * sizeof(mjtNum));

                    // Pipelined: the robots computed their answers to the previous state while this step ran. Each
                    // gets the next state only once it has answered, so its torques always apply one step later.
                    if (answersDue) {
                        lock.unlock();
                        RobotManager::instance().receiveCommandMessages();
                        answersDue = false;
                        lock.lock();
                    }

                    // Camera frames are asked for and published at any substep, not only at the end of a control step:
                    // evenly spaced whatever their rate. Each is published once. Never if disabled (--no-images).
                    const bool publishImages = publishImagesEnabled_;
                    RobotManager::instance().sendStateMessages(publishImages);
                    const auto tick = static_cast<int64_t>(data_->time * cameraFps_ + 1e-6);  // 1e-6: the time is a sum of steps, a hair off
                    if (publishImages && tick != frameTick) {
                        frameTick = tick;
                        Camera::frameRequested = true;  // render the frames for a later step
                        Camera::frameRequested.notify_one();
                    }
                }
                if (pipelined_)
                    answersDue = true;  // waited for before the next state
                else
                    RobotManager::instance().receiveCommandMessages();  // the torques of the next step answer this state
            }
            // DEBUG: real time spent computing kControlDecimation physics steps, vs. the sim-time budget they represent.
            // double stepsElapsedMs = std::chrono::duration<double, std::milli>(clock::now() - stepsStart).count();
            // double stepsBudgetMs = kControlDecimation * sim_dt * 1000.0;
            // std::cout << "[SimulationThread] tutto il ciclo impiega " << stepsElapsedMs << " ms (sim-time budget " << stepsBudgetMs << " ms)" <<
            // std::endl;

            next_step_time += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(kTimestepPolicy));
            std::this_thread::sleep_until(next_step_time);

            // A control step that took longer than its time is made up by the next ones, which then do not wait: the
            // simulation keeps up with the clock on average. Not when it is far behind (slower than real time, or
            // paused in a debugger): it would then run flat out for as long to catch up.
            if (clock::now() - next_step_time > std::chrono::milliseconds(200))
                next_step_time = clock::now();
        } else {
            // When paused, sleep briefly to avoid busy-waiting
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            // Reset next_step_time when paused to avoid catching up when playd
            next_step_time = clock::now();
        }
    }
}

void SimulationThread::stop() {
    running_ = false;
    wait();
}

void SimulationThread::pause() {
    paused_ = true;
}

void SimulationThread::play() {
    paused_ = false;
}

bool SimulationThread::isPaused() {
    return paused_;
}

void SimulationThread::setPublishImages(bool enabled) {
    publishImagesEnabled_ = enabled;
}

void SimulationThread::setCameraFps(double fps) {
    cameraFps_ = fps;
}

void SimulationThread::setPipelined(bool pipelined) {
    pipelined_ = pipelined;
}

}  // namespace spqr
