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

    // 6. Queda do host lógico migra o host para o Cliente A; quando o último sai, a sala fecha.
    hostLogico.disconnect();
    server.tick(0.05F);
    const auto* salaMigrada = server.findSession(codigoSalaA);
    verificar(salaMigrada != nullptr && salaMigrada->hostPeerId == clienteSalaA.localPeerId() &&
                  salaMigrada->playerCount == 1,
              "Sala A deve migrar o host para o Cliente A quando o host lógico sair");
    verificar(server.sessionCount() == 2, "Ambas as salas devem permanecer ativas após migração");

    clienteSalaA.disconnect();
    server.tick(0.05F);
    verificar(server.findSession(codigoSalaA) == nullptr, "Sala A deve ser encerrada quando ficar vazia");
    verificar(server.sessionCount() == 1, "Sala B deve permanecer ativa");

    server.stop();
}

void testarCaminhosDeErroEEntrada() {
    using namespace nimbo::networking;
    using namespace nimbo::server;

    // 1. start() sem sessão deve retornar false.
    {
        ServerConfig cfg;
        cfg.name = "Sem Sessao";
        DedicatedServer semSessao(cfg, nullptr);
        verificar(!semSessao.start(), "Servidor sem sessão de rede não deve iniciar");
    }

    // 2. Host que não permite abrir porta / falha ao hospedar (duplicado no mesmo endereço).
    auto hub = std::make_shared<LoopbackNetworkHub>();
    auto hostSessao = std::make_unique<LoopbackNetworkSession>(hub, "loopback://edge-test");

    ServerConfig config;
    config.name = "NimboServer Edge";
    config.maxConnections = 4;
    config.maxPlayersPerSession = 2;
    config.port = 7778;
    config.tickRateHz = 20;

    DedicatedServer server(config, std::move(hostSessao));
    verificar(server.start(), "Servidor edge deve iniciar");

    LoopbackNetworkSession c1(hub, "loopback://edge-test");
    LoopbackNetworkSession c2(hub, "loopback://edge-test");
    LoopbackNetworkSession c3(hub, "loopback://edge-test");
    verificar(c1.connect("loopback://edge-test"), "c1 conecta");
    verificar(c2.connect("loopback://edge-test"), "c2 conecta");
    verificar(c3.connect("loopback://edge-test"), "c3 conecta no transporte");
    server.tick(0.05F);

    verificar(server.playerCount() == 3, "Servidor deve aceitar 3 clientes dentro de maxConnections=4");
    verificar(server.findPlayer(c1.localPeerId()) != nullptr, "findPlayer deve localizar c1");
    verificar(server.findPlayer(9999) == nullptr, "findPlayer deve retornar nullptr para peer inexistente");

    (void)c1.poll();
    (void)c2.poll();
    (void)c3.poll();

    // 3. Pacote inválido e PlayerInput malformado / válido
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents, {0x01, 0x02}, true);
    PlayerInputPacket input{1, 1.0F, 0.5F, 0.25F, -0.1F, 0};
    c1.send(kHostPeerId, NetworkChannel::UnreliableState, encodePlayerInput(input, 1), false);
    server.tick(0.1F);
    const auto* p1 = server.findPlayer(c1.localPeerId());
    verificar(p1 != nullptr && (p1->x != 0.0F || p1->z != 0.0F), "PlayerInput válido deve mover o jogador no tick");

    // 4. CreateSession inválido e JoinSession inválido / inexistente / versão errada / duplicado / sala cheia
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents,
            {static_cast<std::uint8_t>(LobbyMessageType::CreateSession)}, true);
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents,
            {static_cast<std::uint8_t>(LobbyMessageType::JoinSession)}, true);
    server.tick(0.05F);

    CreateSessionRequest req{"Sala Dupla", "folklore", "0.3.0", "mapa.map", 0x1111U, 2, true};
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeCreateSession(req, 2), true);
    server.tick(0.05F);
    std::string codigo;
    for (const auto& ev : c1.poll()) {
        SessionMetadata meta{};
        if (decodeSessionCreated(ev.payload, meta)) codigo = meta.sessionId;
    }
    verificar(!codigo.empty(), "Sala dupla deve ser criada");

    // Join inexistente
    JoinSessionRequest joinInex{"ZZZ-ZZZ", "folklore", "0.3.0", 0x1111U};
    c2.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinInex, 3), true);
    // Join versão incompatível
    JoinSessionRequest joinVersao{codigo, "folklore", "9.9.9", 0x1111U};
    c2.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinVersao, 4), true);
    // Join duplicado pelo host (c1)
    JoinSessionRequest joinDup{codigo, "folklore", "0.3.0", 0x1111U};
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinDup, 5), true);
    // Join válido por c2 (enche a sala 2/2)
    c2.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinDup, 6), true);
    // Join de c3 em sala cheia deve ser rejeitado
    c3.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeJoinSession(joinDup, 7), true);
    server.tick(0.05F);
    bool c3Rejeitado = false;
    for (const auto& ev : c3.poll()) {
        std::string motivo;
        if (decodeJoinRejected(ev.payload, motivo)) c3Rejeitado = true;
    }
    verificar(c3Rejeitado, "c3 deve ser rejeitado quando a sala estiver cheia (2/2)");
    (void)c1.poll();
    (void)c2.poll();

    // Relay direcionado de c1 para c2
    RelayPacket relayDireto{codigo, c1.localPeerId(), c2.localPeerId(), {9, 8, 7}};
    c1.send(kHostPeerId, NetworkChannel::UnreliableState, encodeRelayPacket(relayDireto, 7), false);
    server.tick(0.05F);
    bool recebeuDireto = false;
    for (const auto& ev : c2.poll()) {
        RelayPacket out{};
        if (decodeRelayPacket(ev.payload, out) && out.data.size() == 3 && out.data[0] == 9) {
            recebeuDireto = true;
        }
    }
    verificar(recebeuDireto, "Relay direcionado deve chegar apenas ao destinatário da mesma sala");

    // c2 sai via LeaveSession (não encerra sala)
    c2.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeLeaveSession(8), true);
    server.tick(0.05F);
    const auto* salaAposSaida = server.findSession(codigo);
    verificar(salaAposSaida != nullptr && salaAposSaida->playerCount == 1,
              "LeaveSession de membro não-host deve manter a sala aberta");

    // c1 cria outra sala estando já em uma sala (removePlayerFromSession automático)
    CreateSessionRequest req2{"Sala Nova", "folklore", "0.3.0", "mapa.map", 0x1111U, 2, true};
    c1.send(kHostPeerId, NetworkChannel::ReliableEvents, encodeCreateSession(req2, 9), true);
    server.tick(0.05F);
    verificar(server.findSession(codigo) == nullptr && server.sessionCount() == 1,
              "Host criar nova sala deve encerrar a anterior");

    server.stop();

    // 5. Verifica que maxConnections=2 no servidor headless aceita exatamente 2 clientes remotos
    // e rejeita o 3º com JoinRejected.
    {
        auto hubCap = std::make_shared<LoopbackNetworkHub>();
        auto hostCap = std::make_unique<LoopbackNetworkSession>(hubCap, "loopback://cap-test");
        ServerConfig capCfg;
        capCfg.name = "Cap Test";
        capCfg.maxConnections = 2;
        capCfg.maxPlayersPerSession = 2;
        capCfg.port = 7779;
        capCfg.tickRateHz = 20;

        DedicatedServer capServer(capCfg, std::move(hostCap));
        verificar(capServer.start(), "Servidor cap deve iniciar");

        LoopbackNetworkSession a(hubCap, "loopback://cap-test");
        LoopbackNetworkSession b(hubCap, "loopback://cap-test");
        LoopbackNetworkSession c(hubCap, "loopback://cap-test");
        verificar(a.connect("loopback://cap-test"), "a conecta");
        verificar(b.connect("loopback://cap-test"), "b conecta");
        verificar(!c.connect("loopback://cap-test"), "c deve ser bloqueado no transporte quando maxConnections=2");
        capServer.tick(0.05F);

        verificar(capServer.playerCount() == 2, "Servidor headless com maxConnections=2 deve aceitar 2 clientes");

        // Pacote gigante e flood acima de rate limit devem ser descartados sem derrubar o servidor.
        std::vector<std::uint8_t> gigante(capCfg.maxPacketBytes + 100, 0xAB);
        a.send(kHostPeerId, NetworkChannel::UnreliableState, gigante, false);
        for (std::uint32_t i = 0; i < capCfg.maxPacketsPerSecond + 5; ++i) {
            a.send(kHostPeerId, NetworkChannel::UnreliableState, encodeListSessions(i + 1), false);
        }
        capServer.tick(0.05F);
        const auto* playerA = capServer.findPlayer(a.localPeerId());
        verificar(playerA != nullptr && playerA->droppedPackets >= 6,
                  "Pacotes acima do tamanho máximo ou do rate limit devem ser descartados");
        // Após 1 segundo, a janela de rate limit é zerada.
        capServer.tick(0.25F);
        capServer.tick(0.25F);
        capServer.tick(0.25F);
        capServer.tick(0.25F);
        const auto* playerAAfter = capServer.findPlayer(a.localPeerId());
        verificar(playerAAfter != nullptr && playerAAfter->packetsInWindow == 0,
                  "Janela de rate limit deve resetar após 1 segundo");
        capServer.stop();
    }
}

} // namespace

int main() {
    try {
        testarLobbyERelay();
        testarCaminhosDeErroEEntrada();
        std::cout << "NimboServerTests: OK\n";
        return 0;
    } catch (const std::exception& erro) {
        std::cerr << erro.what() << '\n';
        return 1;
    }
}
