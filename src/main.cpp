/**
 * @file
 * @brief Ponto de entrada do servidor dedicado headless NimboServer (V1 Lobby + Relay sobre UDP/ENet).
 */
#include "DedicatedServer.h"

#include "nimbo/core/Logger.h"
#include "nimbo/networking/EnetNetworkSession.h"
#include "nimbo/networking/LoopbackNetworkSession.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

nimbo::server::ServerConfig lerArgumentos(int argc, char* argv[], int& maxTicks) {
    nimbo::server::ServerConfig config;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--name" && i + 1 < argc) {
            config.name = argv[++i];
        } else if (arg == "--max-connections" && i + 1 < argc) {
            config.maxConnections = static_cast<std::uint16_t>(std::clamp(std::atoi(argv[++i]), 1, 255));
        } else if (arg == "--max-players" && i + 1 < argc) {
            config.maxPlayersPerSession = static_cast<std::uint8_t>(std::clamp(std::atoi(argv[++i]), 1, 8));
        } else if (arg == "--port" && i + 1 < argc) {
            config.port = static_cast<std::uint16_t>(std::max(1, std::atoi(argv[++i])));
        } else if (arg == "--tick-rate" && i + 1 < argc) {
            config.tickRateHz = static_cast<std::uint16_t>(std::max(1, std::atoi(argv[++i])));
        } else if (arg == "--ticks" && i + 1 < argc) {
            maxTicks = std::max(0, std::atoi(argv[++i]));
        }
    }
    return config;
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    int maxTicks = 0; // 0 = execução contínua até encerramento externo (Ctrl+C).
    const auto config = lerArgumentos(argc, argv, maxTicks);

    std::unique_ptr<nimbo::networking::INetworkSession> session;
    if (nimbo::networking::isEnetAvailable()) {
        session = nimbo::networking::createEnetNetworkSession();
        nimbo::core::logInfo("NimboServer: usando transporte real UDP (ENet).");
    } else {
        auto hub = std::make_shared<nimbo::networking::LoopbackNetworkHub>();
        session = std::make_unique<nimbo::networking::LoopbackNetworkSession>(hub, "loopback://nimbo-server");
        nimbo::core::logInfo("NimboServer: ENet desabilitado; usando Loopback em memória.");
    }

    nimbo::server::DedicatedServer server(config, std::move(session));
    if (!server.start()) {
        return 1;
    }

    std::cout << "NimboServer aguardando clientes em 0.0.0.0:" << config.port
              << " (Ctrl+C para encerrar).\n" << std::flush;

    const float fixedDt = 1.0F / static_cast<float>(config.tickRateHz);
    const auto sleepDuration = std::chrono::microseconds(
        static_cast<std::int64_t>(fixedDt * 1'000'000.0F));

    int executedTicks = 0;
    while (server.isRunning() && (maxTicks == 0 || executedTicks < maxTicks)) {
        server.tick(fixedDt);
        ++executedTicks;
        if (maxTicks == 0 || executedTicks < maxTicks) {
            std::this_thread::sleep_for(sleepDuration);
        }
    }

    server.stop();
    std::cout << "NimboServer finalizado apos " << executedTicks << " tick(s).\n";
    return 0;
}
