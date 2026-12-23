# NimboServer

Servidor dedicado **V1 (Lobby + Relay por código de sessão)** construído sobre a **NimboEngine**.

Projetado para redes locais (LAN) sem precisar carregar mapas nem assets no servidor:
- **Até 32 conexões simultâneas** no servidor (`--max-connections 32`).
- **Até 8 jogadores por sessão** (`--max-players 8`).
- **Códigos curtos de sessão** no formato `XXX-XXX` (sem caracteres ambíguos `0/O/1/I`).
- **Compatibilidade garantida:** valida `gameId`, `gameVersion` e `mapHash` antes de permitir entrada em uma sala.
- **Broadcast de salas públicas:** anuncia criação, atualização e encerramento para que os clientes listem/selecionem sessões pela interface.
- **Isolamento estrito de relay:** pacotes só são repassados entre peers da mesma sessão; o criador da sala atua como host lógico (IA, chefes Lua e regras do jogo).
- **Evolução futura:** o contrato `INetworkSession` permite plugar **ENet** (UDP/LAN) e futuramente **Steam Networking** sem alterar o núcleo do servidor.

## Como compilar e testar

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug --parallel
ctest --test-dir build -C Debug --output-on-failure
```

O CMake detecta automaticamente `../NimboEngine/build` (ou `../NimboEngine/install`).

## Execução rápida (smoke)

```powershell
.\build\Debug\NimboServer.exe --name "Santuario LAN" --max-connections 32 --max-players 8 --tick-rate 20 --ticks 5
```

## Licença

O **NimboServer** adota o mesmo licenciamento da **NimboEngine**: [PolyForm Noncommercial License 1.0.0](LICENSE). Para detalhes comerciais e avisos adicionais, consulte [COMMERCIAL.md](COMMERCIAL.md) e [NOTICE](NOTICE).
