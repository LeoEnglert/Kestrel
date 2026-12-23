#!/usr/bin/env python3
"""gas: LLVM's ".bundle_lock align_to_end" (KST-173).

kestrel-cc's rewriter (tools/kcc/krewrite.py) puts every call in a group
".bundle_lock align_to_end ... .bundle_unlock": the call ends where a 32-byte
bundle ends, so the return address is a bundle start (the Verifier's rule).
GNU as has .bundle_lock but pads only so a group does not cross a bundle.
Here the group's alignment frag gets the group's size with a flag bit
(BUNDLE_END) in fr_subtype, and relaxation pads so the group ends on the
boundary.

Also: a thread-local's @tpoff in a 32-bit operand ("leal x@tpoff(%r11),
%r11d", what the rewriter makes of TLS addresses: Kestrel's addresses are 32
bits) is accepted, as clang does; the sum is cut to 32 bits anyway.

    binutils-bundle-align-to-end.py SRC    (the unpacked binutils source)
"""
import sys

src = sys.argv[1]


def patch(path, edits):
    with open(path) as f:
        s = f.read()
    if 'BUNDLE_END' in s:
        return
    for old, new in edits:
        if s.count(old) != 1:
            sys.exit(f'{path}: cannot find {old[:60]!r}')
        s = s.replace(old, new)
    with open(path, 'w') as f:
        f.write(s)


patch(src + '/gas/read.c', [
    ('static unsigned int bundle_lock_depth;',
     'static unsigned int bundle_lock_depth;\n\n'
     '/* .bundle_lock align_to_end (Kestrel): the group ends on a bundle boundary. */\n'
     'static int bundle_lock_align_to_end;'),
    ('''void
s_bundle_lock (int arg ATTRIBUTE_UNUSED)
{
  demand_empty_rest_of_line ();
''', '''void
s_bundle_lock (int arg ATTRIBUTE_UNUSED)
{
  int to_end = 0;
  SKIP_WHITESPACE ();
  if (strncmp (input_line_pointer, "align_to_end", 12) == 0)
    {
      input_line_pointer += 12;
      to_end = 1;
    }
  demand_empty_rest_of_line ();
'''),
    ('''      bundle_lock_frchain = frchain_now;
      bundle_lock_frag = start_bundle ();''',
     '''      bundle_lock_frchain = frchain_now;
      bundle_lock_frag = start_bundle ();
      bundle_lock_align_to_end = to_end;'''),
    ('''  else
    finish_bundle (bundle_lock_frag, size);

  bundle_lock_frag = NULL;''',
     '''  else if (bundle_lock_align_to_end)
    {
      /* BUNDLE_END: relaxation pads so that the group ends on the boundary */
      bundle_lock_frag->fr_offset = bundle_align_p2;
      bundle_lock_frag->fr_subtype = BUNDLE_END | size;
      if (bundle_align_p2 > OCTETS_PER_BYTE_POWER)
        record_alignment (now_seg, bundle_align_p2 - OCTETS_PER_BYTE_POWER);
    }
  else
    finish_bundle (bundle_lock_frag, size);

  bundle_lock_frag = NULL;
  bundle_lock_align_to_end = 0;'''),
])

patch(src + '/gas/as.h', [
    ('#define BAD_CASE(val)',
     '/* an alignment frag\'s fr_subtype: pad so that the next (size & ~BUNDLE_END)\n'
     '   bytes end on the boundary (.bundle_lock align_to_end) */\n'
     '#define BUNDLE_END 0x40000000u\n\n#define BAD_CASE(val)'),
])

patch(src + '/gas/write.c', [
    ('''	    addressT offset = relax_align (address, (int) fragP->fr_offset);

	    if (fragP->fr_subtype != 0 && offset > fragP->fr_subtype)
	      offset = 0;''',
     '''	    addressT offset = relax_align (address, (int) fragP->fr_offset);

	    if (fragP->fr_subtype & BUNDLE_END)
	      offset = (-(address + (fragP->fr_subtype & ~BUNDLE_END)))
		       & ~((addressT) ~0 << fragP->fr_offset);
	    else if (fragP->fr_subtype != 0 && offset > fragP->fr_subtype)
	      offset = 0;'''),
    ('''		  if (fragP->fr_subtype != 0)
		    {
		      if (oldoff > fragP->fr_subtype)
			oldoff = 0;
		      if (newoff > fragP->fr_subtype)
			newoff = 0;
		    }''',
     '''		  if (fragP->fr_subtype & BUNDLE_END)
		    {
		      addressT m = ~((addressT) ~0 << offset);
		      addressT n = fragP->fr_subtype & ~BUNDLE_END;
		      oldoff = (-(was_address + fragP->fr_fix + n)) & m;
		      newoff = (-(address + fragP->fr_fix + n)) & m;
		    }
		  else if (fragP->fr_subtype != 0)
		    {
		      if (oldoff > fragP->fr_subtype)
			oldoff = 0;
		      if (newoff > fragP->fr_subtype)
			newoff = 0;
		    }'''),
])

patch(src + '/gas/config/tc-i386.c', [
    ('''      if (size == 4 && (flag_code != CODE_64BIT || disallow_64bit_reloc))
	sign = -1;''',
     '''      if (size == 4 && (flag_code != CODE_64BIT || disallow_64bit_reloc))
	sign = -1;
      /* BUNDLE_END patch (Kestrel): @tpoff in 32-bit operands, as clang */
      if (size == 4 && other == BFD_RELOC_X86_64_TPOFF32)
	sign = -1;'''),
])
