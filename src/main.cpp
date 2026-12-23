/**
 * @file
 * @brief Ponto de entrada do servidor dedicado headless NimboServer (V1 Lobby + Relay sobre UDP/ENet).
 */
#include "DedicatedServer.h"

#include "nimbo/core/Logger.h"
#include "nimbo/networking/EnetNetworkSession.h"
#include "nimbo/networking/LanDiscovery.h"
#include "nimbo/networking/LoopbackNetworkSession.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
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

std::atomic<bool> gStopRequested{false};

#ifdef _WIN32
BOOL WINAPI consoleCtrlHandler(DWORD signal) {
    if (signal == CTRL_C_EVENT || signal == CTRL_BREAK_EVENT || signal == CTRL_CLOSE_EVENT) {
        gStopRequested.store(true);
        return TRUE;
    }
    return FALSE;
}
#else
void signalHandler(int) {
    gStopRequested.store(true);
}
#endif

void imprimirAjuda() {
    std::cout << "Uso: NimboServer [opções]\n"
              << "  --name <nome>               Nome exibido no servidor (padrão: NimboServer)\n"
              << "  --max-connections <1..254>  Máximo de clientes simultâneos (padrão: 32)\n"
              << "  --max-players <1..8>        Máximo de jogadores por sessão (padrão: 8)\n"
              << "  --port <1..65535>           Porta UDP do servidor (padrão: 7777)\n"
              << "  --discovery-port <1..65535> Porta UDP de descoberta LAN (padrão: 7778)\n"
              << "  --no-lan-discovery          Desativa o anúncio automático por broadcast LAN\n"
              << "  --tick-rate <1..240>        Taxa de atualização em Hz (padrão: 20)\n"
              << "  --ticks <N>                 Encerra após N ticks (0 = contínuo)\n"
              << "  --help, -h                  Exibe esta ajuda\n";
}

struct CliOptions {
    nimbo::server::ServerConfig server{};
    int maxTicks{0};
    bool showHelp{false};
    bool lanDiscovery{true};
    std::uint16_t discoveryPort{nimbo::networking::kDefaultLanDiscoveryPort};
};

bool parseUint(std::string_view text, int minVal, int maxVal, int& outVal) {
    int parsed = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (ec != std::errc{} || ptr != text.data() + text.size() || parsed < minVal || parsed > maxVal) {
        return false;
    }
    outVal = parsed;
    return true;
}

bool lerArgumentos(int argc, char* argv[], CliOptions& opts) {
    opts.showHelp = false;
    auto& config = opts.server;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto requireValue = [&](const char* flag) -> std::string_view {
            if (i + 1 >= argc) {
                std::cerr << "[ERROR] Valor ausente para " << flag << ".\n";
                return {};
            }
            return argv[++i];
        };

        if (arg == "--help" || arg == "-h") {
            opts.showHelp = true;
            return true;
        } else if (arg == "--no-lan-discovery") {
            opts.lanDiscovery = false;
        } else if (arg == "--discovery-port") {
            const auto v = requireValue("--discovery-port");
            int val = 0;
            if (v.empty() || !parseUint(v, 1, 65535, val)) {
                std::cerr << "[ERROR] --discovery-port deve ser um inteiro entre 1 e 65535.\n";
                return false;
            }
            opts.discoveryPort = static_cast<std::uint16_t>(val);
        } else if (arg == "--name") {
            const auto v = requireValue("--name");
            if (v.empty()) return false;
            config.name = std::string(v);
        } else if (arg == "--max-connections") {
            const auto v = requireValue("--max-connections");
            int val = 0;
            if (v.empty() || !parseUint(v, 1, 254, val)) {
                std::cerr << "[ERROR] --max-connections deve ser um inteiro entre 1 e 254.\n";
                return false;
            }
            config.maxConnections = static_cast<std::uint16_t>(val);
        } else if (arg == "--max-players") {
            const auto v = requireValue("--max-players");
            int val = 0;
            if (v.empty() || !parseUint(v, 1, 8, val)) {
                std::cerr << "[ERROR] --max-players deve ser um inteiro entre 1 e 8.\n";
                return false;
            }
            config.maxPlayersPerSession = static_cast<std::uint8_t>(val);
        } else if (arg == "--port") {
            const auto v = requireValue("--port");
            int val = 0;
            if (v.empty() || !parseUint(v, 1, 65535, val)) {
                std::cerr << "[ERROR] --port deve ser um inteiro entre 1 e 65535.\n";
                return false;
            }
            config.port = static_cast<std::uint16_t>(val);
        } else if (arg == "--tick-rate") {
            const auto v = requireValue("--tick-rate");
            int val = 0;
            if (v.empty() || !parseUint(v, 1, 240, val)) {
                std::cerr << "[ERROR] --tick-rate deve ser um inteiro entre 1 e 240.\n";
                return false;
            }
            config.tickRateHz = static_cast<std::uint16_t>(val);
        } else if (arg == "--ticks") {
            const auto v = requireValue("--ticks");
            int val = 0;
            if (v.empty() || !parseUint(v, 0, 1000000000, val)) {
                std::cerr << "[ERROR] --ticks deve ser um inteiro >= 0.\n";
                return false;
            }
            opts.maxTicks = val;
        } else {
            std::cerr << "[ERROR] Argumento desconhecido: " << arg << " (use --help).\n";
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#else
    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);
#endif
    CliOptions opts;
    if (!lerArgumentos(argc, argv, opts)) {
        return 1;
    }
    if (opts.showHelp) {
        imprimirAjuda();
        return 0;
    }
    const auto& config = opts.server;
    const int maxTicks = opts.maxTicks;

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

    nimbo::networking::LanDiscoveryAdvertiser advertiser;
    if (opts.lanDiscovery) {
        if (advertiser.start(opts.discoveryPort)) {
            nimbo::core::logInfo("NimboServer: descoberta LAN ativa na porta UDP " +
                                 std::to_string(opts.discoveryPort) + ".");
        } else {
            nimbo::core::logWarning("NimboServer: não foi possível ativar descoberta LAN.");
        }
    }

    std::cout << "NimboServer aguardando clientes em 0.0.0.0:" << config.port
              << " (Ctrl+C para encerrar).\n" << std::flush;

    const float fixedDt = 1.0F / static_cast<float>(config.tickRateHz);
    const auto tickDuration = std::chrono::microseconds(
        static_cast<std::int64_t>(fixedDt * 1'000'000.0F));
    auto nextTick = std::chrono::steady_clock::now();
    auto nextBeacon = nextTick;

    int executedTicks = 0;
    while (server.isRunning() && !gStopRequested.load() && (maxTicks == 0 || executedTicks < maxTicks)) {
        server.tick(fixedDt);
        ++executedTicks;
        const auto nowAfterTick = std::chrono::steady_clock::now();
        if (advertiser.isRunning() && nowAfterTick >= nextBeacon) {
            nimbo::networking::LanServerInfo beacon;
            beacon.gamePort = config.port;
            beacon.playerCount = static_cast<std::uint16_t>(server.playerCount());
            beacon.maxConnections = config.maxConnections;
            beacon.activeSessions = static_cast<std::uint16_t>(server.sessionCount());
            beacon.serverName = config.name;
            (void)advertiser.broadcast(beacon);
            nextBeacon = nowAfterTick + std::chrono::seconds(2);
        }
        nextTick += tickDuration;
        if (!gStopRequested.load() && (maxTicks == 0 || executedTicks < maxTicks)) {
            const auto now = std::chrono::steady_clock::now();
            if (nextTick > now) {
                std::this_thread::sleep_until(nextTick);
            } else {
                // Evita acúmulo de atraso caso um tick demore mais que o orçamento.
                nextTick = now;
            }
        }
    }

    advertiser.stop();
    server.stop();
    std::cout << "NimboServer finalizado apos " << executedTicks << " tick(s).\n";
    return 0;
}
