#include "DedicatedServer.h"

#include "nimbo/networking/LoopbackNetworkSession.h"
#include "nimbo/networking/LobbyProtocol.h"
#include "nimbo/networking/Protocol.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void verificar(bool condicao, const char* mensagem) {
    if (!condicao) throw std::runtime_error(mensagem);
}

void testarLobbyERelay() {
    using namespace nimbo::networking;
    using namespace nimbo::server;

    auto hub = std::make_shared<LoopbackNetworkHub>();
    auto hostSession = std::make_unique<LoopbackNetworkSession>(hub, "loopback://lobby-test");

    ServerConfig config;
    config.name = "NimboServer LAN V1";
    config.maxConnections = 32;
    config.maxPlayersPerSession = 8;
    config.port = 7777;
    config.tickRateHz = 20;

    DedicatedServer server(config, std::move(hostSession));
    verificar(server.start(), "Servidor deve iniciar corretamente");

    LoopbackNetworkSession hostLogico(hub, "loopback://lobby-test");
    LoopbackNetworkSession clienteSalaA(hub, "loopback://lobby-test");
    LoopbackNetworkSession intrusoSalaB(hub, "loopback://lobby-test");

    verificar(hostLogico.connect("loopback://lobby-test"), "Host lógico deve conectar");
    verificar(clienteSalaA.connect("loopback://lobby-test"), "Cliente A deve conectar");
    verificar(intrusoSalaB.connect("loopback://lobby-test"), "Cliente B deve conectar");

    server.tick(0.05F);
    verificar(server.playerCount() == 3, "Servidor deve registrar os 3 clientes");
    (void)hostLogico.poll();
    (void)clienteSalaA.poll();
    (void)intrusoSalaB.poll();

    // 1. Host lógico cria sala A com metadados do mapa.
    CreateSessionRequest reqA{"Santuario Co-op", "folklore", "0.3.0", "folklore_sanctuary.map", 0xABCD1234U, 8, true};
    hostLogico.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeCreateSession(reqA, 1), true);
    server.tick(0.05F);

    std::string codigoSalaA;
    for (const auto& ev : hostLogico.poll()) {
        SessionMetadata meta{};
        if (decodeSessionCreated(ev.payload, meta)) {
            codigoSalaA = meta.sessionId;
        }
    }
    verificar(codigoSalaA.size() == 7 && codigoSalaA[3] == '-', "Servidor deve gerar código curto XXX-XXX");

    // Cliente A deve ter recebido broadcast da criação da sala A.
    bool recebeuBroadcastCriacao = false;
    for (const auto& ev : clienteSalaA.poll()) {
        SessionBroadcastAction action{};
        SessionMetadata meta{};
        if (decodeSessionBroadcast(ev.payload, action, meta) &&
            action == SessionBroadcastAction::Created && meta.sessionId == codigoSalaA) {
            recebeuBroadcastCriacao = true;
        }
    }
    verificar(recebeuBroadcastCriacao, "Clientes devem receber broadcast quando nova sessão pública é criada");

    // 2. Tentativa com mapHash errado deve ser rejeitada.
    JoinSessionRequest joinErrado{codigoSalaA, "folklore", "0.3.0", 0xDEADBEEFU};
    clienteSalaA.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinErrado, 2), true);
    server.tick(0.05F);

    bool foiRejeitado = false;
    for (const auto& ev : clienteSalaA.poll()) {
        std::string motivo;
        if (decodeJoinRejected(ev.payload, motivo)) {
            foiRejeitado = true;
        }
    }
    verificar(foiRejeitado, "Servidor deve rejeitar entrada quando mapHash não bate");

    // 3. ListSessions deve retornar a sala A com metadados.
    clienteSalaA.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeListSessions(3), true);
    server.tick(0.05F);
    bool listouSala = false;
    for (const auto& ev : clienteSalaA.poll()) {
        std::vector<SessionMetadata> lista;
        if (decodeSessionList(ev.payload, lista) && lista.size() == 1 && lista[0].sessionId == codigoSalaA) {
            listouSala = true;
        }
    }
    verificar(listouSala, "ListSessions deve listar a sala pública criada");

    // 4. Entrada válida na sala A.
    JoinSessionRequest joinValido{codigoSalaA, "folklore", "0.3.0", 0xABCD1234U};
    clienteSalaA.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinValido, 4), true);
    server.tick(0.05F);

    bool entrouSalaA = false;
    for (const auto& ev : clienteSalaA.poll()) {
        SessionMetadata meta{};
        if (decodeSessionJoined(ev.payload, meta) && meta.sessionId == codigoSalaA && meta.playerCount == 2) {
            entrouSalaA = true;
        }
    }
    verificar(entrouSalaA, "Cliente A deve entrar na sala A com metadados compatíveis");

    // 5. Intruso cria sala B e NÃO pode receber relay da sala A.
    CreateSessionRequest reqB{"Outra Sala", "folklore", "0.3.0", "folklore_sanctuary.map", 0xABCD1234U, 8, true};
    intrusoSalaB.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeCreateSession(reqB, 5), true);
    server.tick(0.05F);
    (void)intrusoSalaB.poll();
    (void)clienteSalaA.poll();
    (void)hostLogico.poll();

    RelayPacket relay{codigoSalaA, hostLogico.localPeerId(), 0, {1, 2, 3, 4}};
    hostLogico.send(kHostPeerId, NetworkChannel::UnreliableState, encodeRelayPacket(relay, 6), false);
    server.tick(0.05F);

    bool clienteARecebeuRelay = false;
    for (const auto& ev : clienteSalaA.poll()) {
        RelayPacket out{};
        if (decodeRelayPacket(ev.payload, out) && out.data.size() == 4 && out.data[3] == 4) {
            clienteARecebeuRelay = true;
        }
    }
    verificar(clienteARecebeuRelay, "Cliente A deve receber relay da própria sala");

    bool intrusoRecebeuRelay = false;
    for (const auto& ev : intrusoSalaB.poll()) {
        RelayPacket out{};
        if (decodeRelayPacket(ev.payload, out)) {
            intrusoRecebeuRelay = true;
        }
    }
    verificar(!intrusoRecebeuRelay, "Relay nunca deve vazar pacotes entre salas diferentes");

    // 6. Queda do host lógico encerra a sala A e mantém a sala B ativa.
    hostLogico.disconnect();
    server.tick(0.05F);
    verificar(server.findSession(codigoSalaA) == nullptr, "Sala A deve ser encerrada quando o host lógico sair");
    verificar(server.sessionCount() == 1, "Sala B deve permanecer ativa");

    server.stop();
}

} // namespace

int main() {
    try {
        testarLobbyERelay();
        std::cout << "NimboServerTests: OK\n";
        return 0;
    } catch (const std::exception& erro) {
        std::cerr << erro.what() << '\n';
        return 1;
    }
}
