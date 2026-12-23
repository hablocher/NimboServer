/**
 * @file
 * @brief Implementação do servidor dedicado V1 (Lobby + Relay por código de sessão) do NimboServer.
 */
#include "DedicatedServer.h"

#include "nimbo/core/Logger.h"

#include <algorithm>
#include <cmath>

namespace nimbo::server {

DedicatedServer::DedicatedServer(ServerConfig config, std::unique_ptr<networking::INetworkSession> session)
    : config_(std::move(config)), session_(std::move(session)) {
    if (config_.tickRateHz == 0) config_.tickRateHz = 20;
    if (config_.maxConnections == 0) config_.maxConnections = networking::kDefaultMaxServerConnections;
    config_.maxPlayersPerSession = std::clamp<std::uint8_t>(
        config_.maxPlayersPerSession, 1, networking::kMaxPlayersPerSession);
}

DedicatedServer::~DedicatedServer() {
    stop();
}

bool DedicatedServer::start() {
    if (running_) return true;
    if (!session_) {
        core::logError("NimboServer: nenhuma sessão de rede foi fornecida.");
        return false;
    }

    // O servidor headless não conta como jogador: solicita maxConnections + 1 slots no transporte.
    const std::uint8_t transportCap = static_cast<std::uint8_t>(std::min<std::uint32_t>(static_cast<std::uint32_t>(config_.maxConnections) + 1U, 255U));
    const networking::SessionDescription desc{config_.name, transportCap, config_.port};
    if (!session_->host(desc)) {
        core::logError("NimboServer: falha ao hospedar servidor '" + config_.name + "'.");
        return false;
    }

    running_ = true;
    currentTick_ = 0;
    players_.clear();
    sessions_.clear();
    core::logInfo("NimboServer V1 (Lobby+Relay) iniciado: '" + config_.name +
                  "' | conexoes_max=" + std::to_string(config_.maxConnections) +
                  " | jogadores_por_sala=" + std::to_string(config_.maxPlayersPerSession) +
                  " | porta=" + std::to_string(config_.port) +
                  " | tick=" + std::to_string(config_.tickRateHz) + " Hz");
    return true;
}

void DedicatedServer::stop() {
    if (!running_) return;
    if (session_) {
        const auto aviso = networking::encodeServerNotice("Servidor encerrado.", nextSequence_++);
        session_->broadcast(networking::NetworkChannel::ReliableEvents, aviso, true);
        session_->disconnect();
    }
    players_.clear();
    sessions_.clear();
    running_ = false;
    core::logInfo("NimboServer encerrado.");
}

void DedicatedServer::tick(float deltaSeconds) {
    if (!running_ || !session_) return;

    const auto eventos = session_->poll();
    for (const auto& evento : eventos) {
        switch (evento.kind) {
            case networking::NetworkEventKind::Connected:
                handleConnected(evento.peerId);
                break;
            case networking::NetworkEventKind::Disconnected:
                handleDisconnected(evento.peerId);
                break;
            case networking::NetworkEventKind::Message:
                handleMessage(evento);
                break;
        }
    }

    const float clampedDt = std::clamp(deltaSeconds, 0.0F, 0.25F);
    for (auto& [_, player] : players_) {
        player.rateWindowElapsed += clampedDt;
        if (player.rateWindowElapsed >= 1.0F) {
            player.rateWindowElapsed = 0.0F;
            player.packetsInWindow = 0;
        }
    }
    integratePlayers(clampedDt);
    ++currentTick_;
    broadcastSnapshots();
}

const ConnectedPlayer* DedicatedServer::findPlayer(networking::PeerId peerId) const {
    auto it = players_.find(peerId);
    return (it != players_.end()) ? &it->second : nullptr;
}

const networking::SessionMetadata* DedicatedServer::findSession(const std::string& sessionId) const {
    auto it = sessions_.find(sessionId);
    return (it != sessions_.end()) ? &it->second.metadata : nullptr;
}

void DedicatedServer::handleConnected(networking::PeerId peerId) {
    if (players_.size() >= config_.maxConnections) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Servidor cheio (limite de conexões atingido).", nextSequence_++),
                       true);
        return;
    }

    ConnectedPlayer player;
    player.peerId = peerId;
    players_[peerId] = player;

    const networking::WelcomePacket welcome{peerId, config_.tickRateHz, config_.name};
    session_->send(peerId,
                   networking::NetworkChannel::ReliableEvents,
                   networking::encodeWelcome(welcome, nextSequence_++),
                   true);
    core::logInfo("NimboServer: cliente conectado (PeerId=" + std::to_string(peerId) +
                  ", total=" + std::to_string(players_.size()) + ").");
}

void DedicatedServer::handleDisconnected(networking::PeerId peerId) {
    removePlayerFromSession(peerId, true);
    if (players_.erase(peerId) > 0) {
        core::logInfo("NimboServer: cliente desconectado (PeerId=" + std::to_string(peerId) +
                      ", total=" + std::to_string(players_.size()) + ").");
    }
}

bool DedicatedServer::checkRateLimit(networking::PeerId peerId, std::size_t payloadSize) {
    auto it = players_.find(peerId);
    if (it == players_.end()) return false;
    auto& player = it->second;

    if (config_.maxPacketBytes > 0 && payloadSize > config_.maxPacketBytes) {
        ++player.droppedPackets;
        if (player.droppedPackets == 1 || (player.droppedPackets % 50) == 0) {
            core::logWarning("NimboServer: pacote acima do limite descartado (PeerId=" +
                             std::to_string(peerId) + ", bytes=" + std::to_string(payloadSize) + ").");
        }
        return false;
    }

    if (config_.maxPacketsPerSecond > 0) {
        ++player.packetsInWindow;
        if (player.packetsInWindow > config_.maxPacketsPerSecond) {
            ++player.droppedPackets;
            if (player.packetsInWindow == config_.maxPacketsPerSecond + 1) {
                core::logWarning("NimboServer: rate limit excedido pelo PeerId=" + std::to_string(peerId) + ".");
            }
            return false;
        }
    }
    return true;
}

void DedicatedServer::handleMessage(const networking::NetworkEvent& event) {
    if (!checkRateLimit(event.peerId, event.payload.size())) {
        return;
    }

    // 1. Verifica primeiro se é uma mensagem do protocolo de Lobby + Relay.
    networking::LobbyMessageType lobbyType{};
    if (networking::peekLobbyMessageType(event.payload, lobbyType)) {
        switch (lobbyType) {
            case networking::LobbyMessageType::CreateSession:
                handleCreateSession(event.peerId, event.payload);
                return;
            case networking::LobbyMessageType::ListSessions:
                handleListSessions(event.peerId);
                return;
            case networking::LobbyMessageType::JoinSession:
                handleJoinSession(event.peerId, event.payload);
                return;
            case networking::LobbyMessageType::LeaveSession:
                handleLeaveSession(event.peerId);
                return;
            case networking::LobbyMessageType::RelayPacket:
                handleRelayPacket(event.peerId, event.payload);
                return;
            default:
                return;
        }
    }

    // 2. Caso contrário, verifica mensagens do protocolo base (ex.: PlayerInput).
    networking::PacketHeader header{};
    if (!networking::peekPacketHeader(event.payload, header)) {
        core::logError("NimboServer: pacote inválido descartado do PeerId=" + std::to_string(event.peerId));
        return;
    }

    if (header.type == networking::MessageType::PlayerInput) {
        networking::PlayerInputPacket input{};
        if (!networking::decodePlayerInput(event.payload, input)) {
            core::logError("NimboServer: PlayerInput malformado do PeerId=" + std::to_string(event.peerId));
            return;
        }
        auto it = players_.find(event.peerId);
        if (it == players_.end()) return;
        input.moveForward = std::clamp(input.moveForward, -1.0F, 1.0F);
        input.moveRight = std::clamp(input.moveRight, -1.0F, 1.0F);
        input.pitch = std::clamp(input.pitch, -1.45F, 1.45F);
        it->second.lastInput = input;
        it->second.yaw = input.yaw;
        it->second.pitch = input.pitch;
    }
}

void DedicatedServer::handleCreateSession(networking::PeerId peerId, const std::vector<std::uint8_t>& payload) {
    auto playerIt = players_.find(peerId);
    if (playerIt == players_.end()) return;

    networking::CreateSessionRequest req{};
    if (!networking::decodeCreateSession(payload, req)) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Solicitação de criação de sessão inválida.", nextSequence_++),
                       true);
        return;
    }

    if (!playerIt->second.sessionId.empty()) {
        removePlayerFromSession(peerId, false);
    }

    if (req.name.size() > 64) req.name.resize(64);
    if (req.gameId.size() > 32) req.gameId.resize(32);
    if (req.gameVersion.size() > 32) req.gameVersion.resize(32);
    if (req.mapId.size() > 128) req.mapId.resize(128);

    ServerSession room;
    room.metadata.sessionId = generateUniqueSessionId();
    room.metadata.name = req.name.empty() ? ("Sala " + room.metadata.sessionId) : req.name;
    room.metadata.gameId = req.gameId;
    room.metadata.gameVersion = req.gameVersion;
    room.metadata.mapId = req.mapId;
    room.metadata.mapHash = req.mapHash;
    room.metadata.hostPeerId = peerId;
    room.metadata.playerCount = 1;
    room.metadata.maxPlayers = std::clamp<std::uint8_t>(req.maxPlayers, 1, config_.maxPlayersPerSession);
    room.metadata.isPublic = req.isPublic;
    room.members.insert(peerId);

    const auto metaCopy = room.metadata;
    sessions_.emplace(metaCopy.sessionId, std::move(room));
    playerIt->second.sessionId = metaCopy.sessionId;

    session_->send(peerId,
                   networking::NetworkChannel::ReliableEvents,
                   networking::encodeSessionCreated(metaCopy, nextSequence_++),
                   true);
    if (metaCopy.isPublic) {
        broadcastSessionEvent(networking::SessionBroadcastAction::Created, metaCopy);
    }
    core::logInfo("NimboServer: sessão criada '" + metaCopy.name + "' (ID=" + metaCopy.sessionId +
                  ", mapa=" + metaCopy.mapId + ", host=" + std::to_string(peerId) + ").");
}

void DedicatedServer::handleListSessions(networking::PeerId peerId) {
    std::vector<networking::SessionMetadata> publicas;
    publicas.reserve(sessions_.size());
    for (const auto& [_, room] : sessions_) {
        if (room.metadata.isPublic) {
            publicas.push_back(room.metadata);
        }
    }
    session_->send(peerId,
                   networking::NetworkChannel::ReliableEvents,
                   networking::encodeSessionList(publicas, nextSequence_++),
                   true);
}

void DedicatedServer::handleJoinSession(networking::PeerId peerId, const std::vector<std::uint8_t>& payload) {
    auto playerIt = players_.find(peerId);
    if (playerIt == players_.end()) return;

    networking::JoinSessionRequest req{};
    if (!networking::decodeJoinSession(payload, req)) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Solicitação de entrada inválida.", nextSequence_++),
                       true);
        return;
    }

    auto roomIt = sessions_.find(req.sessionId);
    if (roomIt == sessions_.end()) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Sessão não encontrada para o ID informado.", nextSequence_++),
                       true);
        return;
    }

    auto& room = roomIt->second;
    if (room.members.contains(peerId)) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeSessionJoined(room.metadata, nextSequence_++),
                       true);
        return;
    }
    if (room.members.size() >= room.metadata.maxPlayers) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Sessão cheia.", nextSequence_++),
                       true);
        return;
    }
    if (room.metadata.gameId != req.gameId || room.metadata.gameVersion != req.gameVersion) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Versão ou jogo incompatível com a sessão.", nextSequence_++),
                       true);
        return;
    }
    if (room.metadata.mapHash != req.mapHash) {
        session_->send(peerId,
                       networking::NetworkChannel::ReliableEvents,
                       networking::encodeJoinRejected("Mapa incompatível (hash diferente do host).", nextSequence_++),
                       true);
        return;
    }

    if (!playerIt->second.sessionId.empty() && playerIt->second.sessionId != req.sessionId) {
        removePlayerFromSession(peerId, false);
    }

    room.members.insert(peerId);
    room.metadata.playerCount = static_cast<std::uint8_t>(room.members.size());
    playerIt->second.sessionId = room.metadata.sessionId;

    session_->send(peerId,
                   networking::NetworkChannel::ReliableEvents,
                   networking::encodeSessionJoined(room.metadata, nextSequence_++),
                   true);
    if (room.metadata.isPublic) {
        broadcastSessionEvent(networking::SessionBroadcastAction::Updated, room.metadata);
    }
    core::logInfo("NimboServer: PeerId=" + std::to_string(peerId) + " entrou na sessão " +
                  room.metadata.sessionId + " (" + std::to_string(room.metadata.playerCount) + "/" +
                  std::to_string(room.metadata.maxPlayers) + ").");
}

void DedicatedServer::handleLeaveSession(networking::PeerId peerId) {
    removePlayerFromSession(peerId, false);
}

void DedicatedServer::handleRelayPacket(networking::PeerId peerId, const std::vector<std::uint8_t>& payload) {
    auto playerIt = players_.find(peerId);
    if (playerIt == players_.end() || playerIt->second.sessionId.empty()) return;

    networking::RelayPacket packet{};
    if (!networking::decodeRelayPacket(payload, packet)) return;

    // Isolamento estrito: só permite relay para a própria sala do remetente.
    auto roomIt = sessions_.find(playerIt->second.sessionId);
    if (roomIt == sessions_.end() || packet.sessionId != roomIt->first) return;

    packet.senderPeerId = peerId;
    const auto encoded = networking::encodeRelayPacket(packet, nextSequence_++);
    const auto& room = roomIt->second;

    if (packet.targetPeerId == networking::kInvalidPeerId) {
        for (const auto memberId : room.members) {
            if (memberId != peerId) {
                session_->send(memberId, networking::NetworkChannel::UnreliableState, encoded, false);
            }
        }
    } else if (room.members.contains(packet.targetPeerId) && packet.targetPeerId != peerId) {
        session_->send(packet.targetPeerId, networking::NetworkChannel::UnreliableState, encoded, false);
    }
}

void DedicatedServer::removePlayerFromSession(networking::PeerId peerId, bool /*disconnected*/) {
    auto playerIt = players_.find(peerId);
    if (playerIt == players_.end() || playerIt->second.sessionId.empty()) return;

    const std::string sessionId = playerIt->second.sessionId;
    playerIt->second.sessionId.clear();

    auto roomIt = sessions_.find(sessionId);
    if (roomIt == sessions_.end()) return;

    auto& room = roomIt->second;
    const bool eraHost = (room.metadata.hostPeerId == peerId);
    room.members.erase(peerId);

    if (room.members.empty()) {
        // Último membro saiu: encerra a sala.
        const auto closedMeta = room.metadata;
        sessions_.erase(roomIt);
        if (closedMeta.isPublic) {
            broadcastSessionEvent(networking::SessionBroadcastAction::Closed, closedMeta);
        }
        core::logInfo("NimboServer: sessão encerrada (ID=" + sessionId + ").");
    } else if (eraHost) {
        // Migração determinística de host: promove o menor PeerId restante na sala.
        networking::PeerId novoHost = *std::min_element(room.members.begin(), room.members.end());
        room.metadata.hostPeerId = novoHost;
        room.metadata.playerCount = static_cast<std::uint8_t>(room.members.size());
        const auto updatedMeta = room.metadata;

        const auto notice = networking::encodeServerNotice(
            "O host saiu. Novo host da sessão " + sessionId + ": PeerId " + std::to_string(novoHost) + ".",
            nextSequence_++);
        for (const auto remainingPeer : room.members) {
            session_->send(remainingPeer, networking::NetworkChannel::ReliableEvents, notice, true);
        }
        if (updatedMeta.isPublic) {
            broadcastSessionEvent(networking::SessionBroadcastAction::Updated, updatedMeta);
        }
        core::logInfo("NimboServer: host migrado na sessão " + sessionId + " para PeerId=" +
                      std::to_string(novoHost) + ".");
    } else {
        room.metadata.playerCount = static_cast<std::uint8_t>(room.members.size());
        if (room.metadata.isPublic) {
            broadcastSessionEvent(networking::SessionBroadcastAction::Updated, room.metadata);
        }
    }
}

std::string DedicatedServer::generateUniqueSessionId() {
    for (int i = 0; i < 1000; ++i) {
        const auto candidate = networking::generateSessionCode(nextSessionSeed_++);
        if (!sessions_.contains(candidate)) return candidate;
    }
    return "SRV-" + std::to_string(nextSessionSeed_++);
}

void DedicatedServer::broadcastSessionEvent(networking::SessionBroadcastAction action,
                                            const networking::SessionMetadata& meta) {
    const auto bytes = networking::encodeSessionBroadcast(action, meta, nextSequence_++);
    session_->broadcast(networking::NetworkChannel::ReliableEvents, bytes, true);
}

void DedicatedServer::integratePlayers(float deltaSeconds) {
    const float passo = config_.moveSpeedMetersPerSecond * deltaSeconds;
    for (auto& [_, player] : players_) {
        const float sinYaw = std::sin(player.yaw);
        const float cosYaw = std::cos(player.yaw);
        const float forward = player.lastInput.moveForward;
        const float right = player.lastInput.moveRight;
        const float dx = (-sinYaw * forward + cosYaw * right) * passo;
        const float dz = (-cosYaw * forward - sinYaw * right) * passo;
        if (std::isfinite(dx) && std::isfinite(dz)) {
            player.x += dx;
            player.z += dz;
        }
    }
}

void DedicatedServer::broadcastSnapshots() {
    if (players_.empty()) return;
    // Isola snapshots por sala para evitar vazamento de posição entre sessões e reduzir banda.
    for (const auto& [_, room] : sessions_) {
        if (room.members.size() < 2) continue;
        for (const auto sourcePeer : room.members) {
            const auto playerIt = players_.find(sourcePeer);
            if (playerIt == players_.end()) continue;
            const auto& player = playerIt->second;
            const networking::PlayerSnapshotPacket snap{
                currentTick_,
                player.peerId,
                player.x,
                player.y,
                player.z,
                player.yaw,
                player.pitch,
                player.health
            };
            const auto bytes = networking::encodePlayerSnapshot(snap, nextSequence_++);
            for (const auto targetPeer : room.members) {
                if (targetPeer != sourcePeer) {
                    session_->send(targetPeer, networking::NetworkChannel::UnreliableState, bytes, false);
                }
            }
        }
    }
}

} // namespace nimbo::server
