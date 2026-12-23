#include "DedicatedServer.h"

#include "nimbo/networking/LoopbackNetworkSession.h"
#include "nimbo/networking/Protocol.h"

#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

void verificar(bool condicao, const char* mensagem) {
    if (!condicao) throw std::runtime_error(mensagem);
}

} // namespace

int main() {
    try {
        using namespace nimbo::networking;
        using namespace nimbo::server;

        auto hub = std::make_shared<LoopbackNetworkHub>();
        auto hostSession = std::make_unique<LoopbackNetworkSession>(hub, "loopback://server-test");

        ServerConfig config;
        config.name = "Sala Oficial Teste";
        config.maxPlayers = 4;
        config.port = 7777;
        config.tickRateHz = 20;

        DedicatedServer server(config, std::move(hostSession));
        verificar(server.start(), "Servidor deve iniciar corretamente");

        LoopbackNetworkSession cliente(hub, "loopback://server-test");
        verificar(cliente.connect("loopback://server-test"), "Cliente deve conectar ao servidor");

        // Primeiro tick processa conexão e envia pacote Welcome.
        server.tick(0.05F);
        verificar(server.playerCount() == 1, "Servidor deve registrar o jogador conectado");

        bool recebeuWelcome = false;
        for (const auto& ev : cliente.poll()) {
            if (ev.kind == NetworkEventKind::Message) {
                WelcomePacket welcome{};
                if (decodeWelcome(ev.payload, welcome)) {
                    recebeuWelcome = (welcome.assignedPeerId == cliente.localPeerId() &&
                                      welcome.tickRateHz == 20 &&
                                      welcome.serverName == "Sala Oficial Teste");
                }
            }
        }
        verificar(recebeuWelcome, "Cliente deve receber pacote Welcome válido do servidor");

        // Cliente envia entrada para frente; servidor integra e envia snapshot autoritativo.
        PlayerInputPacket input{1, 1.0F, 0.0F, 0.0F, 0.0F, 0};
        verificar(cliente.send(kHostPeerId,
                               NetworkChannel::UnreliableState,
                               encodePlayerInput(input, 1),
                               false),
                  "Cliente deve enviar PlayerInput ao servidor");

        server.tick(0.1F);
        const auto* player = server.findPlayer(cliente.localPeerId());
        verificar(player != nullptr && player->z < -0.5F, "Servidor deve mover o jogador ao integrar PlayerInput");

        bool recebeuSnapshot = false;
        for (const auto& ev : cliente.poll()) {
            if (ev.kind == NetworkEventKind::Message) {
                PlayerSnapshotPacket snap{};
                if (decodePlayerSnapshot(ev.payload, snap)) {
                    recebeuSnapshot = (snap.peerId == cliente.localPeerId() &&
                                       std::fabs(snap.z - player->z) < 1e-4F);
                }
            }
        }
        verificar(recebeuSnapshot, "Cliente deve receber PlayerSnapshot autoritativo");

        cliente.disconnect();
        server.tick(0.05F);
        verificar(server.playerCount() == 0, "Servidor deve remover jogador após desconexão");

        server.stop();
        verificar(!server.isRunning(), "Servidor deve encerrar corretamente");

        std::cout << "NimboServerTests: OK\n";
        return 0;
    } catch (const std::exception& erro) {
        std::cerr << erro.what() << '\n';
        return 1;
    }
}
