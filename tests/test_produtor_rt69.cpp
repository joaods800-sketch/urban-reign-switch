// rt69 frente B: produtor ABA (SIGLBLID/STR/VIF1 DIR=0).
#include "check.hpp"
#include "gs/produtor_rt69.hpp"

using namespace ur::gs::rt69;

static void test_siglblid() {
  // Par do frame: id2 (PATH2) depois id1 (PATH3) -> SIGID=3.
  uint64_t v = siglblid_apply(0, 2, 2);
  CHECK(v == 2);
  v = siglblid_apply(v, 1, 1);
  CHECK(v == 3);
  // Ordem inversa tambem fecha 3.
  v = siglblid_apply(siglblid_apply(0, 1, 1), 2, 2);
  CHECK(v == 3);
  // Mask parcial nao toca outros bits nem o LBLID (alta).
  v = siglblid_apply(0xABCDEF0100000003ull, 0, 1);
  CHECK(v == 0xABCDEF0100000002ull);
  // id fora da mask e ignorado.
  CHECK(siglblid_apply(0, 0xFF, 0x3) == 0x3);
}

static void test_clobber() {
  // RMW legitimo: leu 3, escreve 0 (limpa apos tratar).
  CHECK(siglblid_ee_clobber(3, 3, 0) == 0);
  // SIGNAL id1 aplicou depois da leitura (leu 2, virou 3),
  // handler escreve o RMW velho (0): bit0 perdido.
  CHECK(siglblid_ee_clobber(2, 3, 0) == 1);
  // Id2 aplicado depois da leitura, escrita velha apaga bit1.
  CHECK(siglblid_ee_clobber(1, 3, 0) == 2);
  // Escrita que preserva o bit novo nao acusa.
  CHECK(siglblid_ee_clobber(2, 3, 1) == 0);
  // Sem leitura registrada igual ao atual: nada acusa.
  CHECK(siglblid_ee_clobber(0, 0, 0) == 0);
  // Merge: leu 2, SIGNAL id1 aplicou (3), RMW velho escreve
  // 0 -> bit0 preservado, bit1 limpo como o handler quis.
  CHECK(siglblid_ee_merge(2, 3, 0) == 1);
  // RMW legitimo nao muda.
  CHECK(siglblid_ee_merge(3, 3, 0) == 0);
  // LABEL (alta) aplicado depois da leitura tambem preserva.
  CHECK(siglblid_ee_merge(0x3, 0x100000003ull, 0) ==
        0x100000000ull);
}

static void test_chcr() {
  const uint32_t gif = 0x1000A000u, vif1 = 0x10009000u,
                 vif0 = 0x10008000u, sif = 0x1000C000u;
  // Ocupado: STR=1 forcado, guardado intacto.
  ChcrRead r = chcr_read(gif, 0x45, true, false);
  CHECK(r.kind == 1 && (r.value & 0x100u) && !r.clear_stored_str);
  // Give-up: ve 0 mas NAO apaga o guardado (rt68 apagava).
  r = chcr_read(gif, 0x145, true, true);
  CHECK(r.kind == 2 && !(r.value & 0x100u) && !r.clear_stored_str);
  // Ocioso com STR guardado: conclusao observada, pode cair.
  r = chcr_read(vif1, 0x145, false, false);
  CHECK(r.kind == 0 && !(r.value & 0x100u) && r.clear_stored_str);
  // Ocioso sem STR: nada a limpar.
  r = chcr_read(vif0, 0x45, false, false);
  CHECK(r.kind == 0 && !r.clear_stored_str);
  // Canal legado (SIF): comportamento rt68 preservado.
  r = chcr_read(sif, 0x145, true, false);
  CHECK(r.kind == 3 && r.clear_stored_str && !(r.value & 0x100u));
  // Bits fora do STR preservados.
  r = chcr_read(gif, 0x70000145u, true, false);
  CHECK(r.value == 0x70000145u);
}

static void test_vif1_dir0() {
  CHECK(vif1_dir0_action(0x101u) == 0);  // DIR=1 upload
  CHECK(vif1_dir0_action(0x100u) == 1);  // DIR=0 MOD=0 download
  CHECK(vif1_dir0_action(0x104u) == 2);  // DIR=0 MOD=1 chain
  CHECK(vif1_dir0_action(0x108u) == 2);  // DIR=0 MOD=2
  CHECK(vif1_dir0_action(0x105u) == 0);  // DIR=1 chain upload
}

int main() {
  test_siglblid();
  test_clobber();
  test_chcr();
  test_vif1_dir0();
  return TEST_RESULT();
}
