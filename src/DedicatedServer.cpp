/**
 * @file
 * @brief Implementação do loop autoritativo de tick fixo do NimboServer.
 */
#include "DedicatedServer.h"

#include "nimbo/core/Logger.h"

#include <algorithm>
#include <cmath>

namespace nimbo::server {

DedicatedServer::DedicatedServer(ServerConfig config, std::unique_ptr<networking::INetworkSession> session)
    : config_(std::move(config)), session_(std::move(session)) {
    if (config_.tickRateHz == 0) config_.tickRateHz = 20;
    if (config_.maxPlayers == 0) config_.maxPlayers = 1;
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

    const networking::SessionDescription desc{config_.name, config_.maxPlayers, config_.port};
    if (!session_->host(desc)) {
        core::logError("NimboServer: falha ao hospedar sessão '" + config_.name + "'.");
        return false;
    }

    running_ = true;
    currentTick_ = 0;
    players_.clear();
    core::logInfo("NimboServer iniciado: '" + config_.name + "' | max=" + std::to_string(config_.maxPlayers) +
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
    integratePlayers(clampedDt);
    ++currentTick_;
    broadcastSnapshots();
}

const ConnectedPlayer* DedicatedServer::findPlayer(networking::PeerId peerId) const {
    auto it = players_.find(peerId);
    return (it != players_.end()) ? &it->second : nullptr;
}

void DedicatedServer::handleConnected(networking::PeerId peerId) {
    ConnectedPlayer player;
    player.peerId = peerId;
    players_[peerId] = player;

    const networking::WelcomePacket welcome{peerId, config_.tickRateHz, config_.name};
    session_->send(peerId,
                   networking::NetworkChannel::ReliableEvents,
                   networking::encodeWelcome(welcome, nextSequence_++),
                   true);
    core::logInfo("NimboServer: jogador conectado (PeerId=" + std::to_string(peerId) +
                  ", total=" + std::to_string(players_.size()) + ").");
}

void DedicatedServer::handleDisconnected(networking::PeerId peerId) {
    if (players_.erase(peerId) > 0) {
        core::logInfo("NimboServer: jogador desconectado (PeerId=" + std::to_string(peerId) +
                      ", total=" + std::to_string(players_.size()) + ").");
    }
}

void DedicatedServer::handleMessage(const networking::NetworkEvent& event) {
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
    for (const auto& [_, player] : players_) {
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
        session_->broadcast(networking::NetworkChannel::UnreliableState, bytes, false);
    }
}

} // namespace nimbo::server
