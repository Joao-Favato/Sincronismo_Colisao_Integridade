# Etapa 1: Modelagem e planejamento de testes
## 1.1 Sincronismo por botão - Teste unitário

Pré-condição: Ambas as placas (FRDM KL25Z) foram ligadas (conectadas à uma fonte) e reiniciadas (através do botão "reset") para garantir que não houvesse lixo de memória.
Posteriormente, garantimos que os GNDs estivessem conectados e que, o Tx de uma placa estivesse no Rx de outra.

Etapas:

1. Garanta que Rx do microcontrolador 1 esteja conectado ao Tx  do microcontrolador 2, que o Tx do 1 esteja no Rx do 2 e que ambos os GNDs estejam conectados;
2. Faça o upload do código em ambas as placas;
3. Veja se o LED está branco, indicando o estado de "Espera" da sincronização;
4. Aperte o botão;
5. Verifique se uma placa acionou o LED Verde, indicando que está atuando como transmissor e se a outra acionou o LED Vermelho, indicando que está no modo receptor;
6. Espere 5 segundos;
7. Verifique se houve a mudança de estado.


Pós condição: É esperado que ambos os microcontroladores fiquem com os LEDs brancos acesos até o pressionamento do botão. Depois que ele foi ativado, as placas mudarão de função de 5 em 5 segundos, podendo ser visto pela cor do LED.

## Diagrama de sincronismo por botão

<img width = "800" height = "250" alt = "Diagrama" src = "docs\diagramas\sincronizacao\d2_sincronismo_botao.png" />


## 1.2 Detecção de colisão - Teste unitário

Pré-condição: Ambas as placas (FRDM KL25Z) foram ligadas (conectadas à uma fonte) e reiniciadas (através do botão "reset") para garantir que não houvesse lixo de memória.
Posteriormente, garantimos que os GNDs estivessem conectados e que, o Tx de uma placa estivesse no Rx de outra.

Etapas:

1. Garanta que Rx do microcontrolador 1 esteja conectado ao Tx  do microcontrolador 2, que o Tx do 1 esteja no Rx do 2 e que ambos os GNDs estejam conectados;
2. Faça o upload do código em ambas as placas;
3. Veja se o LED está branco, indicando o estado de "Espera" da sincronização;
4. Aperte o botão;
5. As placas começarão a realizar suas respectivas funções (podendo ser identificada à partir das cores dos LEDs) e, no momento que houver uma colisão (LEDs de mesma cor), ambos os LEDs acenderão na cor azul escuro. É importante ressaltar que a colisão pode ocorrer logo após o acionamento do botão.

Pós condição: É esperado que, até momentos antes do acionamento do botão, ambos os LEDs brancos estejam acessos. Após o acionamento, o funcionamento é igual ao do sincronismo, as funções dos LEDs vão alternando de 5 em 5 segundos, até que aconteça alguma colisão (Funções iguais, ou seja, LEDs iguais) e ambos os LEDs fiquem azul escuro.

## Diagrama de detecção de colisão

<img width = "800" height = "300" alt = "Diagrama" src = "docs\diagramas\colisao\d2_detecção_colisão.png" />


## 1.3 Verificação de integridade

Pré-condição: Ambas as placas (FRDM KL25Z) foram ligadas (conectadas à uma fonte) e reiniciadas (através do botão "reset") para garantir que não houvesse lixo de memória.
Posteriormente, garantimos que os GNDs estivessem conectados e que, o Tx de uma placa estivesse no Rx de outra.

Etapas:

1. Garanta que Rx do microcontrolador 1 esteja conectado ao Tx do microcontrolador 2, que o Tx do microcontrolador 1 esteja conectado ao Rx do microcontrolador 2 e ambos os GNDs estejam conectados;
2. Colocar manualmente para que a placa transmissora envie dois pacotes, com o primeiro sendo válido e o segundo inválido;
3. Faça o upload do código em ambas placas;
4. Aperte o Botão;
5. Verificar a coloração dos LEDs em cada ciclo de 5 segundos.

Pós-condição: O LED da placa receptora deve ficar ciano no primeiro momento, indicando que a integridade do primeiro pacote foi atestada com sucesso, e em sequência o LED da placa receptora deve ficar magenta, indicando que houve falha em comprovar a integridade.

## Diagrama de verificação de integridade

<img width = "800" height = "450" alt = "Diagrama" src = "docs\diagramas\integridade\d2_integridade.png" />

# Etapa 2: Desenvolvimento orientado a testes
## 2.1 Sincronismo por botão - Testes

A pré-condição e as etapas foram definidas na Etapa 1: Modelagem e Planejamento de testes e, como não houveram alterações, não serão redefinidas nesta etapa.

Pós condição: Depois de ligar ambos os microcontroladores, eles acenderam na cor branca até que o botão fosse pressionado. Uma vez pressionado, uma placa assumiu a função de Tx (verde) e a outra a função de Rx (vermelho), havendo a troca de funções de 5 em 5 segundos.

<div align="center">
<img width = "300" height = "550" alt = "Diagrama" src = "docs\evidencias\sincronismo\teste_sincronismo_botao.gif" />

Vídeo da evidência disponível em: *docs\evidencias\sincronismo\Evidencia_Sincronismo*
<div align="left">

## 2.2 Detecção de colisão

### 2.2.1 Teste de regressão

Antes de testarmos se o programa de detectar colisões está funcionando, precisamos testar se esta nova implementação não inativou a função antiga (Sincronismo com botão).

Pré-condição: Garantir que o processo de testes seja rigorosamente o mesmo que fizemos para a tarefa 2.1 (Sincronismo com botão), ou seja, resetar os microcontroladores, com o objetivo de ambas as placas estarem em "Idle", posteriormente pressionar o botão para que o processo de transmissão e recepção de dados se inicie, alternando as funções de 5 em 5 segundos.

Pós condição: A função antiga de sincronismo com botão não foi sobrescrita pela adição da função de detecção de colisões.


<div align="center">
<img width = "550" height = "300" alt = "Diagrama" src = "docs\evidencias\colisao\teste_regressao_botao.gif" />

Vídeo da evidência disponível em: *docs\evidencias\colisao\Evidencia_regressao*
<div align="left">

### 2.2.2 Detecção de colisão - Testes

Nesta fase, tivemos que considerar alguns pontos:
1. Se o microcontrolador avisasse, através do LED, os momentos em que colisões aconteciam, a visualização não seria muito clara, visto que pequenas colisões (de ordem de ms) aconteciam de forma recorrente e o LED acendia e apagava muito rápido.
2. Se, na primeira colisão, os microcontroladores parassem de transmitir e receber informações, dando espaço somente para o aviso de colisão pelo LED azul, o problema da visualização seria resolvido, contudo, em vários momentos havia uma pequena colisão logo após pressionarmos o botão, tornando a função de sincronização inútil.
3. Para resolvermos estes problemas, decidimos indicar apenas colisões de mais de 300ms, então colisões imperceptíveis não fariam o programa parar e não haveria nenhuma dificuldade na visualização, pois na primeira colisão, o programa é finalizado.

Pós condição: O programa consegiu, com sucesso, identificar colisões e as mostrar através da ligação do LED Azul.

**OBSERVAÇÃO:** Para o vídeo abaixo (evidência), tivemos que inicializar cada placa em momentos diferentes (forçando uma colisão), pois em tentativas de gravação anteriores não havia colisão alguma.

<div align="center">
<img width = "550" height = "300" alt = "Diagrama" src = "docs\evidencias\colisao\teste_colisao.gif" />

Vídeo da evidência disponível em: *docs\evidencias\colisao\Evidencia_colisao*
<div align="left">