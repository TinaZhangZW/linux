// SPDX-License-Identifier: GPL-2.0-only
#include "test_util.h"
#include "kvm_util.h"
#include "processor.h"
#include "svm_util.h"

#define L2_GUEST_STACK_SIZE 64

static uint64_t npf_target __aligned(PAGE_SIZE);

static void l2_guest_code(void)
{
	asm volatile("mov (%0), %%rax" : : "r"(&npf_target) : "rax", "memory");
	GUEST_FAIL("L2 access did not cause a nested page fault");
}

static void l2_vmmcall_code(void)
{
	asm volatile("vmmcall");
	GUEST_FAIL("L2 did not exit on VMMCALL");
}

/*
 * Whenever hardware reports DecodeAssist information (insn_len != 0), the bytes
 * KVM reflects into VMCB12 must be the instruction at the current RIP, never
 * stale bytes carried over from a previous L2 exit.
 */
static void assert_decode_assists_sane(struct vmcb *vmcb)
{
	GUEST_ASSERT(vmcb->control.insn_len <=
		     sizeof(vmcb->control.insn_bytes));
	if (vmcb->control.insn_len)
		GUEST_ASSERT(!memcmp(vmcb->control.insn_bytes,
				     (void *)vmcb->save.rip,
				     vmcb->control.insn_len));
}

static void l1_guest_code(struct svm_test_data *svm)
{
	unsigned long l2_guest_stack[L2_GUEST_STACK_SIZE];
	struct vmcb *vmcb = svm->vmcb;

	GUEST_ASSERT(this_cpu_has(X86_FEATURE_DECODEASSISTS));

	generic_svm_setup(svm, l2_guest_code,
			  &l2_guest_stack[L2_GUEST_STACK_SIZE]);

	/* A real nested #NPF must reflect valid decode information to L1. */
	run_guest(vmcb, svm->vmcb_gpa);

	GUEST_ASSERT_EQ(vmcb->control.exit_code, SVM_EXIT_NPF);
	GUEST_ASSERT(vmcb->control.insn_len);
	assert_decode_assists_sane(vmcb);

	/*
	 * Redirect L2 past the still-faulting access to a VMMCALL.  KVM reuses
	 * its internal VMCB02, which now holds the #NPF's decode bytes, so this
	 * exercises the path that must clear DecodeAssist state and ensures the
	 * prior exit's bytes are not leaked into a subsequent exit.
	 */
	vmcb->save.rip = (u64)l2_vmmcall_code;
	run_guest(vmcb, svm->vmcb_gpa);

	GUEST_ASSERT_EQ(vmcb->control.exit_code, SVM_EXIT_VMMCALL);
	assert_decode_assists_sane(vmcb);

	GUEST_DONE();
}

int main(int argc, char *argv[])
{
	gva_t svm_gva, npf_gva;
	gpa_t npf_gpa;
	struct kvm_vcpu *vcpu;
	struct kvm_vm *vm;
	u64 *pte;

	TEST_REQUIRE(kvm_cpu_has(X86_FEATURE_SVM));
	TEST_REQUIRE(kvm_cpu_has(X86_FEATURE_NPT));
	TEST_REQUIRE(kvm_cpu_has(X86_FEATURE_DECODEASSISTS));

	vm = vm_create_with_one_vcpu(&vcpu, l1_guest_code);
	vm_enable_npt(vm);
	vcpu_alloc_svm(vm, &svm_gva);
	npf_gva = (gva_t)&npf_target;
	npf_gpa = addr_gva2gpa(vm, npf_gva);

	tdp_identity_map_default_memslots(vm);
	pte = tdp_get_pte(vm, npf_gpa);
	*pte &= ~PTE_PRESENT_MASK(&vm->stage2_mmu);

	vcpu_args_set(vcpu, 1, svm_gva);
	vcpu_run(vcpu);
	TEST_ASSERT_KVM_EXIT_REASON(vcpu, KVM_EXIT_IO);
	TEST_ASSERT_EQ(get_ucall(vcpu, NULL), UCALL_DONE);

	kvm_vm_free(vm);
	return 0;
}
