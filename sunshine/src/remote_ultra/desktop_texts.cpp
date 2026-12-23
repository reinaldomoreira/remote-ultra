/**
 * @file src/remote_ultra/desktop_texts.cpp
 * @brief Translations of the tray menu, its notifications and the pairing window.
 */
// local includes
#include "desktop_texts.h"

// standard includes
#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

// local includes
#include "src/config.h"

namespace remote_ultra::desktop_texts {
  namespace {
    using text_t = std::pair<std::string_view, const char *>;

    constexpr auto PORTUGUESE = std::to_array<text_t>({
      // Tray menu
      {"Open Sunshine", "Abrir o Sunshine"},
      {"Pair a Device", "Emparelhar um Dispositivo"},
      {"Donate", "Doar"},
      {"Reset Display Device Config", "Redefinir a Configuração dos Monitores"},
      {"Restart", "Reiniciar"},
      {"Quit", "Sair"},
      // Notifications
      {"Sunshine Updates", "Atualizações do Sunshine"},
      {"Sunshine {} is on GitHub. ", "O Sunshine {} está no GitHub. "},
      {"Could not verify your package source.", "Não foi possível verificar a fonte dos seus pacotes."},
      {"Your package source has {} so far.", "Por enquanto, a fonte dos seus pacotes tem a versão {}."},
      {"Not yet available from your package source.", "Ainda não está disponível na fonte dos seus pacotes."},
      {"Sunshine {} is available. Click to view release notes.", "O Sunshine {} está disponível. Clique para ver as novidades."},
      {"Sunshine is up to date.", "O Sunshine está atualizado."},
      {"Could not check for updates. Try again later.", "Não foi possível procurar atualizações. Tente novamente mais tarde."},
      {"Stream Started", "Transmissão Iniciada"},
      {"Streaming started for {}", "Transmissão iniciada: {}"},
      {"Stream Paused", "Transmissão Pausada"},
      {"Streaming paused for {}", "Transmissão pausada: {}"},
      {"Application Stopped", "Aplicativo Encerrado"},
      {"Application {} successfully stopped", "O aplicativo {} foi encerrado"},
      {"Incoming Pairing Request", "Pedido de Emparelhamento"},
      {"Click here to complete the pairing process", "Clique aqui para concluir o emparelhamento"},
      // Pairing window
      {"Start pairing on the other device, choose it here and type the PIN it shows.\n"
       "Any device on the network can send a request under any name: check the address.",
       "Inicie o emparelhamento no outro dispositivo, escolha-o aqui e digite o PIN que ele mostra.\n"
       "Qualquer dispositivo da rede pode enviar um pedido com qualquer nome: confira o endereço."},
      {"Devices asking to pair", "Dispositivos que pedem para emparelhar"},
      {"Device name (not verified)", "Nome do dispositivo (não verificado)"},
      {"Address", "Endereço"},
      {"PIN:", "PIN:"},
      {"Who is pairing", "Quem está emparelhando"},
      {"Whose device is it?", "De quem é o dispositivo?"},
      {"My device: full control, always", "Meu: controle total, sempre"},
      {"A guest", "De um convidado"},
      {"What the guest may do", "O que o convidado pode fazer"},
      {"View only", "Somente ver"},
      {"Gamepad only", "Somente controle de jogo"},
      {"Full control", "Controle total"},
      {"How long the guest has access", "Por quanto tempo o convidado tem acesso"},
      {"For 2 hours", "Por 2 horas"},
      {"For 1 day", "Por 1 dia"},
      {"For 1 week", "Por 1 semana"},
      {"Until I remove it", "Até eu remover"},
      {"Request rejected.", "Pedido recusado."},
      {"The request had already ended.", "O pedido já tinha terminado."},
      {"Address of this computer: %1", "Endereço deste computador: %1"},
      {"This person can do anything you can, including approving other devices.",
       "Esta pessoa pode fazer tudo o que você pode, inclusive aprovar outros dispositivos."},
      {"A gamepad can also reach the desktop where Steam or Game Bar accept one.",
       "Um controle de jogo também pode chegar à área de trabalho onde o Steam ou a Game Bar o aceitam."},
      {"Devices cannot be paired here while this computer is being streamed. End the stream, or use the PIN page of the web UI (\"Open Sunshine\" in the tray menu).",
       "Não é possível emparelhar dispositivos aqui enquanto este computador está sendo transmitido. Encerre a transmissão ou use a página do PIN na interface web (\"Abrir o Sunshine\" no menu da bandeja do sistema)."},
      {"Pairing...", "Emparelhando..."},
      {"%1 is paired.", "%1 foi emparelhado."},
      {"Not paired. The PIN was wrong or the device stopped answering. Start pairing again on the device.",
       "Não foi emparelhado. O PIN estava errado ou o dispositivo parou de responder. Inicie o emparelhamento de novo no dispositivo."},
      {"Pair", "Emparelhar"},
      {"Reject", "Recusar"},
      {"Unnamed device", "Dispositivo sem nome"},
    });
  }  // namespace

  const char *translated(const char *english) {
    if (config::sunshine.locale != "pt_BR") {
      return english;
    }
    const auto found = std::ranges::find(PORTUGUESE, std::string_view {english}, &text_t::first);
    return found == PORTUGUESE.end() ? english : found->second;
  }
}  // namespace remote_ultra::desktop_texts
