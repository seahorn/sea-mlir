// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaInterfaces.td - sea op interfaces ---------------*- tablegen -*-===//

#ifndef SEA_INTERFACES
#define SEA_INTERFACES

include "mlir/IR/OpBase.td"

def Sea_NondetSiteOpInterface : OpInterface<"NondetSiteOpInterface"> {
  let description = [{
    An op that names a program input by a nondet site (`[<site>]`): the
    nondet ops, memhavoc, allocations, and ops of dialects lowered to sea
    that become one of them (`seaimp.var`). A copy of a site made by
    unrolling keeps the site and gets a context (`ctx [3, 0]`,
    docs/design/Unroll.md, "Names"); `sea.program`'s verifier keeps (site,
    context) unique over all of them. The empty context prints nothing.
  }];
  let cppNamespace = "::sea";
  let methods = [
    InterfaceMethod<"The nondet site of the op; none for an op that makes "
                    "no input (a `seaimp.var` with a constant initial "
                    "value).", "std::optional<uint64_t>", "getSite">,
    InterfaceMethod<"The context of the site (`ctx [3, 0]`: the iteration "
                    "indices of the enclosing loops of an unrolled copy, "
                    "outermost first); null for the empty context.",
                    "::mlir::ArrayAttr", "getCtxAttr">,
  ];
  let verify = [{
    return ::sea::verifySiteContext(
        $_op, ::llvm::cast<::sea::NondetSiteOpInterface>($_op).getCtxAttr());
  }];
}

def Sea_BoxBodyReadOpInterface : OpInterface<"BoxBodyReadOpInterface"> {
  let description = [{
    An op of a dialect lowered to sea that may stand in a `sea.box.all`
    body because it only reads memory defined outside the box: the region
    reads of seaimp (`seaimp.load`, `seaimp.is_modified`). Their lowering
    reads the memory before the box. The box's verifier admits them; their
    own verifier says what they read.
  }];
  let cppNamespace = "::sea";
}

def Sea_GlobalObjectOpInterface : OpInterface<"GlobalObjectOpInterface"> {
  let description = [{
    An op that denotes the object of a global variable by its symbol name:
    `sea.global`, and `seaimp.global` of the dialect lowered to sea. Every
    use of one name denotes one object; `sea.program`'s verifier checks
    that size and alignment agree over all of them.
  }];
  let cppNamespace = "::sea";
  let methods = [
    InterfaceMethod<"The global's symbol name.", "::mlir::FlatSymbolRefAttr",
                    "getNameAttr">,
    InterfaceMethod<"The object's size in units.", "uint64_t", "getSize">,
    InterfaceMethod<"The object's alignment.", "uint64_t", "getAlign">,
  ];
}

#endif // SEA_INTERFACES
