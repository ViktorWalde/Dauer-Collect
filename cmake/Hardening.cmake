# Modo depuracao da libstdc++ e endurecimento de binario, ligados por
# DAUERCOLLECT_ENABLE_HARDENING (preset debug-hardened).
#
# _GLIBCXX_DEBUG transforma uso errado da biblioteca padrao -- iterador invalidado, indice
# fora do vetor, `front()` de container vazio, comparador que nao e ordem estrita -- em
# aborto imediato com diagnostico, em vez de comportamento indefinido que so as vezes
# aparece. Muda o ABI dos containers, por isso vale para todos os alvos do build ao mesmo
# tempo; como o projeto nao linka biblioteca C++ de terceiro, nao ha com quem divergir.
#
# -ftrivial-auto-var-init=pattern preenche variavel local nao inicializada com um padrao
# fixo: leitura indevida deixa de depender do lixo da pilha e passa a falhar sempre igual.
function(dauercollect_enable_hardening target_name)
  if(MSVC)
    return()
  endif()

  target_compile_definitions(
    ${target_name}
    PRIVATE _GLIBCXX_DEBUG _GLIBCXX_DEBUG_PEDANTIC _GLIBCXX_ASSERTIONS
  )

  # -U antes de -D: distros como Arch e Fedora ja definem _FORTIFY_SOURCE no compilador, e
  # redefinir sem desfazer vira aviso -- que aqui e erro. FORTIFY so age com otimizacao.
  target_compile_options(
    ${target_name}
    PRIVATE
      -O1
      -U_FORTIFY_SOURCE
      -D_FORTIFY_SOURCE=3
      -fstack-protector-strong
      -fstack-clash-protection
      -ftrivial-auto-var-init=pattern
  )

  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(${target_name} PRIVATE -fcf-protection=full)
  endif()

  target_link_options(${target_name} PRIVATE -Wl,-z,relro,-z,now)
endfunction()
