/**
 * @file src/remote_ultra/desktop_texts.cpp
 * @brief Translations of the tray menu, its notifications, the pairing window and the warning at the start.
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

    // Upstream's texts stay as they are in its files, and get our name here.
    constexpr auto ENGLISH = std::to_array<text_t>({
      {"Sunshine Updates", PROJECT_NAME " Updates"},
      {"Sunshine {} is on GitHub. ", PROJECT_NAME " {} is on GitHub. "},
      {"Sunshine {} is available. Click to view release notes.", PROJECT_NAME " {} is available. Click to view release notes."},
      {"Sunshine is up to date.", PROJECT_NAME " is up to date."},
    });

    constexpr auto PORTUGUESE = std::to_array<text_t>({
      // Tray menu
      {"Open " PROJECT_NAME, "Abrir o " PROJECT_NAME},
      {"Pair a Device", "Emparelhar um Dispositivo"},
      {"Donate", "Doar"},
      {"Reset Display Device Config", "Redefinir a Configuração dos Monitores"},
      {"Restart", "Reiniciar"},
      {"Quit", "Sair"},
      // Notifications
      {"Sunshine Updates", "Atualizações do " PROJECT_NAME},
      {"Sunshine {} is on GitHub. ", "O " PROJECT_NAME " {} está no GitHub. "},
      {"Could not verify your package source.", "Não foi possível verificar o seu repositório de pacotes."},
      {"Your package source has {} so far.", "Por enquanto, o seu repositório de pacotes tem a versão {}."},
      {"Not yet available from your package source.", "Ainda não está disponível no seu repositório de pacotes."},
      {"Sunshine {} is available. Click to view release notes.", "O " PROJECT_NAME " {} está disponível. Clique para ver as novidades."},
      {"Sunshine is up to date.", "O " PROJECT_NAME " está atualizado."},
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
      {"Devices cannot be paired here while this computer is being streamed. End the stream, or use the PIN page of the web UI, which \"This computer\" in " PROJECT_NAME " opens.",
       "Não é possível emparelhar dispositivos aqui enquanto este computador está sendo transmitido. Encerre a transmissão ou use a página do PIN na interface web, que \"Este computador\" no " PROJECT_NAME " abre."},
      {"Devices cannot be paired here while this computer is being streamed. End the stream first.",
       "Não é possível emparelhar dispositivos aqui enquanto este computador está sendo transmitido. Encerre a transmissão primeiro."},
      {"Pairing...", "Emparelhando..."},
      {"%1 is paired.", "%1 foi emparelhado."},
      {"Not paired. The PIN was wrong or the device stopped answering. Start pairing again on the device.",
       "Não foi emparelhado. O PIN estava errado ou o dispositivo parou de responder. Inicie o emparelhamento de novo no dispositivo."},
      {"Invitation link", "Link de convite"},
      {"Type the four digits that your friend tells you, best in a call: their app shows them.\nAnyone who has the link can send a request under any name.",
       "Digite os quatro dígitos que o seu amigo diz a você, de preferência em uma ligação: o aplicativo dele os mostra.\nQualquer pessoa que tenha o link pode enviar um pedido com qualquer nome."},
      {"This device is already paired as \"%1\". Approving replaces its name, what it may do and until when.",
       "Este dispositivo já está emparelhado como \"%1\". Aprovar substitui o nome, o que ele pode fazer e até quando."},
      {"Not approved, and the request ended. If your friend's app says that it was approved, it is at another computer, and your friend should close it.",
       "Não foi aprovado, e o pedido terminou. Se o aplicativo do seu amigo diz que foi aprovado, ele está em outro computador, e o seu amigo deve fechá-lo."},
      {"Pair", "Emparelhar"},
      {"Reject", "Recusar"},
      {"Unnamed device", "Dispositivo sem nome"},
      // Warning at the start about an installed Sunshine
      {"Sunshine is running on this computer or starts with Windows, and " PROJECT_NAME " can't run at the same time. In the Windows Services app, stop \"Sunshine Service\" and set its startup type to Disabled. Then open " PROJECT_NAME " again.",
       "O Sunshine está em execução neste computador ou inicia com o Windows, e o " PROJECT_NAME " não pode ser executado ao mesmo tempo. No aplicativo Serviços do Windows, pare o \"Sunshine Service\" e mude o tipo de inicialização dele para Desativado. Depois, abra o " PROJECT_NAME " de novo."},
      {"Sunshine or another copy of " PROJECT_NAME " is running on this computer and uses the same ports. Close it, then open " PROJECT_NAME " again.",
       "O Sunshine ou outra cópia do " PROJECT_NAME " está em execução neste computador e usa as mesmas portas. Feche o programa e depois abra o " PROJECT_NAME " de novo."},
      {"Sunshine or another copy of " PROJECT_NAME " is running on this Mac, and only one of them can. Quit it, then turn " PROJECT_NAME " on again.",
       "O Sunshine ou outra cópia do " PROJECT_NAME " está em execução neste Mac, e só um deles pode ficar aberto. Encerre o programa e depois ative o " PROJECT_NAME " de novo."},
    });
  }  // namespace

  const char *translated(const char *english) {
    const auto find_in = [english](const auto &texts) {
      const auto found = std::ranges::find(texts, std::string_view {english}, &text_t::first);
      return found == texts.end() ? english : found->second;
    };
    return config::sunshine.locale == "pt_BR" ? find_in(PORTUGUESE) : find_in(ENGLISH);
  }
}  // namespace remote_ultra::desktop_texts
