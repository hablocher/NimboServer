# NimboServer

Servidor dedicado autoritativo (*headless*) construído sobre a **NimboEngine**.

O projeto foi isolado em repositório próprio para manter a separação entre:
- **NimboEngine** (engine pública e contratos de rede/simulação);
- **NimboServer** (servidor dedicado sem janela/renderizador);
- **Jogos clientes** (ex.: `NimboFolkloreAdvanced`).

## Estado atual

- Loop autoritativo de tick fixo (`DedicatedServer`) com suporte a configuração via linha de comando (`--name`, `--max-players`, `--port`, `--tick-rate`, `--ticks`).
- Protocolo binário versionado (`Welcome`, `PlayerInput`, `PlayerSnapshot`, `ServerNotice`, `DestructionEvent`) fornecido pela `NimboEngine`.
- Transporte inicial em memória (`LoopbackNetworkSession`) pronto para testes determinísticos no `ctest`; o backend UDP real (**ENet** atrás de PIMPL) poderá ser plugado sem alterar a lógica do servidor.

## Como compilar e testar

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug --parallel
ctest --test-dir build -C Debug --output-on-failure
```

O CMake detecta automaticamente `../NimboEngine/build` (ou `../NimboEngine/install`).

## Execução rápida (smoke)

```powershell
.\build\Debug\NimboServer.exe --name "Santuario LAN" --max-players 8 --tick-rate 20 --ticks 5
```
