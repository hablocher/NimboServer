/**
 * @file
 * @brief Servidor dedicado autoritativo headless construído sobre a NimboEngine.
 * Gerencia sessões, tick fixo, recebimento de entradas e broadcast de snapshots.
 */
#pragma once

#include "nimbo/networking/Networking.h"
#include "nimbo/networking/Protocol.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace nimbo::server {

/// Parâmetros de execução do servidor dedicado.
struct ServerConfig {
    std::string name{"NimboServer"};
    std::uint8_t maxPlayers{8};
    std::uint16_t port{7777};
    std::uint16_t tickRateHz{20};
    float moveSpeedMetersPerSecond{6.5F};
};

/// Estado autoritativo mantido pelo servidor para cada cliente conectado.
struct ConnectedPlayer {
    networking::PeerId peerId{networking::kInvalidPeerId};
    float x{0.0F};
    float y{0.0F};
    float z{0.0F};
    float yaw{0.0F};
    float pitch{0.0F};
    float health{100.0F};
    networking::PlayerInputPacket lastInput{};
};

/**
 * @brief Loop autoritativo de tick fixo independente de renderizador ou janela.
 * Aceita qualquer implementação de `INetworkSession` (Loopback em testes ou ENet/UDP em produção).
 */
class DedicatedServer {
public:
    DedicatedServer(ServerConfig config, std::unique_ptr<networking::INetworkSession> session);
    ~DedicatedServer();

    /// Inicia a hospedagem da sessão autoritativa.
    bool start();

    /// Encerra a sessão e limpa o estado dos jogadores conectados.
    void stop();

    /// Executa um passo autoritativo (drena eventos de rede, integra movimento e envia snapshots).
    void tick(float deltaSeconds);

    /// Indica se o servidor está ativo.
    bool isRunning() const noexcept { return running_; }

    /// Número de ticks executados desde `start()`.
    std::uint32_t currentTick() const noexcept { return currentTick_; }

    /// Quantidade atual de clientes conectados.
    std::size_t playerCount() const noexcept { return players_.size(); }

    /// Consulta o estado autoritativo de um jogador pelo seu PeerId (ou nullptr se ausente).
    const ConnectedPlayer* findPlayer(networking::PeerId peerId) const;

    /// Acesso somente leitura à configuração ativa.
    const ServerConfig& config() const noexcept { return config_; }

private:
    void handleConnected(networking::PeerId peerId);
    void handleDisconnected(networking::PeerId peerId);
    void handleMessage(const networking::NetworkEvent& event);
    void integratePlayers(float deltaSeconds);
    void broadcastSnapshots();

    ServerConfig config_{};
    std::unique_ptr<networking::INetworkSession> session_{};
    bool running_{false};
    std::uint32_t currentTick_{0};
    std::uint32_t nextSequence_{1};
    std::unordered_map<networking::PeerId, ConnectedPlayer> players_{};
};

} // namespace nimbo::server
