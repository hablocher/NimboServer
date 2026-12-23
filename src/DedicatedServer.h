/**
 * @file
 * @brief Servidor dedicado V1 (Lobby + Relay por código de sessão) sobre a NimboEngine.
 * Não requer mapas nem assets: coordena salas, valida compatibilidade (gameId/versão/mapHash),
 * anuncia sessões criadas e repassa pacotes isolados por sala até 32 conexões (8 por sala).
 */
#pragma once

#include "nimbo/networking/LobbyProtocol.h"
#include "nimbo/networking/Networking.h"
#include "nimbo/networking/Protocol.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nimbo::server {

/// Parâmetros de execução do servidor dedicado.
struct ServerConfig {
    std::string name{"NimboServer"};
    std::uint16_t maxConnections{networking::kDefaultMaxServerConnections}; ///< Até 32 conexões simultâneas.
    std::uint8_t maxPlayersPerSession{networking::kMaxPlayersPerSession};    ///< Até 8 jogadores por sessão.
    std::uint16_t port{7777};
    std::uint16_t tickRateHz{20};
    float moveSpeedMetersPerSecond{6.5F};
    std::size_t maxPacketBytes{4096};       ///< Tamanho máximo permitido por pacote recebido.
    std::uint32_t maxPacketsPerSecond{120}; ///< Limite de pacotes por segundo por cliente (anti-flood).
};

/// Estado autoritativo mantido pelo servidor para cada cliente conectado.
struct ConnectedPlayer {
    networking::PeerId peerId{networking::kInvalidPeerId};
    std::string sessionId{};
    float x{0.0F};
    float y{0.0F};
    float z{0.0F};
    float yaw{0.0F};
    float pitch{0.0F};
    float health{100.0F};
    networking::PlayerInputPacket lastInput{};
    std::uint32_t packetsInWindow{0};
    float rateWindowElapsed{0.0F};
    std::uint32_t droppedPackets{0};
};

/// Representação interna de uma sala/sessão ativa no servidor de Lobby + Relay.
struct ServerSession {
    networking::SessionMetadata metadata{};
    std::unordered_set<networking::PeerId> members{};
};

/**
 * @brief Servidor headless de tick fixo com suporte a Lobby + Relay por código de sessão.
 * Aceita qualquer implementação de `INetworkSession` (Loopback em testes, ENet/LAN ou Steam Networking no futuro).
 */
class DedicatedServer {
public:
    DedicatedServer(ServerConfig config, std::unique_ptr<networking::INetworkSession> session);
    ~DedicatedServer();

    /// Inicia a hospedagem do servidor.
    bool start();

    /// Encerra todas as sessões, notifica clientes e desconecta.
    void stop();

    /// Executa um tick fixo (drena eventos de rede, processa lobby/relay e integra movimento básico).
    void tick(float deltaSeconds);

    /// Indica se o servidor está ativo.
    bool isRunning() const noexcept { return running_; }

    /// Número de ticks executados desde `start()`.
    std::uint32_t currentTick() const noexcept { return currentTick_; }

    /// Quantidade atual de clientes conectados ao servidor (limite: `maxConnections`).
    std::size_t playerCount() const noexcept { return players_.size(); }

    /// Quantidade atual de sessões/salas ativas.
    std::size_t sessionCount() const noexcept { return sessions_.size(); }

    /// Consulta o estado de um jogador pelo seu PeerId.
    const ConnectedPlayer* findPlayer(networking::PeerId peerId) const;

    /// Consulta os metadados de uma sessão pelo seu código `sessionId`.
    const networking::SessionMetadata* findSession(const std::string& sessionId) const;

    /// Acesso somente leitura à configuração ativa.
    const ServerConfig& config() const noexcept { return config_; }

private:
    void handleConnected(networking::PeerId peerId);
    void handleDisconnected(networking::PeerId peerId);
    void handleMessage(const networking::NetworkEvent& event);
    bool checkRateLimit(networking::PeerId peerId, std::size_t payloadSize);

    void handleCreateSession(networking::PeerId peerId, const std::vector<std::uint8_t>& payload);
    void handleListSessions(networking::PeerId peerId);
    void handleJoinSession(networking::PeerId peerId, const std::vector<std::uint8_t>& payload);
    void handleLeaveSession(networking::PeerId peerId);
    void handleRelayPacket(networking::PeerId peerId, const std::vector<std::uint8_t>& payload);

    void removePlayerFromSession(networking::PeerId peerId, bool disconnected);
    std::string generateUniqueSessionId();
    void broadcastSessionEvent(networking::SessionBroadcastAction action, const networking::SessionMetadata& meta);

    void integratePlayers(float deltaSeconds);
    void broadcastSnapshots();

    ServerConfig config_{};
    std::unique_ptr<networking::INetworkSession> session_{};
    bool running_{false};
    std::uint32_t currentTick_{0};
    std::uint32_t nextSequence_{1};
    std::uint64_t nextSessionSeed_{1};
    std::unordered_map<networking::PeerId, ConnectedPlayer> players_{};
    std::unordered_map<std::string, ServerSession> sessions_{};
};

} // namespace nimbo::server
