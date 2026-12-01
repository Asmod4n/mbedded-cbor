# Fails when a ported header reaches memory by any way but the read core.
# Reads the AST that clang dumps as JSON for one translation unit, limited to namespace cbor
# (-Xclang -ast-dump=json -Xclang -ast-dump-filter=cbor). Looks at each node that lies in a header of the list of
# ported headers. A call of a function, of a member or of a constructor passes when the function is declared in
# core.hpp or in a ported header, or when the allow list holds its class, its name and its signature. A name
# that depends on a template parameter passes when the allow list holds it. A subscript of a class passes when the
# allow list holds it with the type of its container. A pointer step, a subscript of an array, a
# cast that the allow list does not hold, a union, new, delete, goto and throw never pass. clang writes the value of
# a template argument of an enum type as a cast of C under a SubstNonTypeTemplateParmExpr. No text holds that cast,
# and it passes.
# usage: python3 -I check.py <ast.json> <ported headers> <allow list> [--print]
#   --print shows each key that the ported headers use and whether it passes; it is the way to write an entry.
import json
import sys

CORE = "include/cbor/core.hpp"
REFUSED_KINDS = {
    "ArraySubscriptExpr": "a subscript",
    "CXXNewExpr": "new",
    "CXXDeleteExpr": "delete",
    "GotoStmt": "goto",
    "IndirectGotoStmt": "goto",
    "CXXThrowExpr": "throw",
    "CXXReinterpretCastExpr": "reinterpret_cast",
    "CXXConstCastExpr": "const_cast",
    "CXXDynamicCastExpr": "dynamic_cast",
    "CStyleCastExpr": "a cast of C",
    "BuiltinBitCastExpr": "bit_cast",
}
LISTED_CASTS = ("CXXStaticCastExpr", "CXXFunctionalCastExpr")
REFUSED_IMPLICIT_CASTS = ("BitCast", "IntegralToPointer", "PointerToIntegral", "ReinterpretMemberPointer",
                          "BaseToDerived", "LValueBitCast")
DEPENDENT_KINDS = ("CXXDependentScopeMemberExpr", "UnresolvedMemberExpr", "UnresolvedLookupExpr",
                   "DependentScopeDeclRefExpr", "CXXUnresolvedConstructExpr")
POINTER_STEPS = ("+", "-", "+=", "-=", "++", "--")
WRAPPERS = ("ImplicitCastExpr", "ParenExpr", "MaterializeTemporaryExpr", "ExprWithCleanups")


def documents_of(text):
    decoder, at, documents = json.JSONDecoder(), 0, []
    while at < len(text):
        while at < len(text) and text[at].isspace():
            at += 1
        if at == len(text):
            break
        document, at = decoder.raw_decode(text, at)
        documents.append(document)
    return documents


class Locations:
    """clang writes the file of a location only where it differs from the location before it."""

    def __init__(self):
        self.file = None
        self.line = None

    def read(self, location):
        if not isinstance(location, dict):
            return
        for part in ("spellingLoc", "expansionLoc"):
            if part in location:
                self.read(location[part])
        if "file" in location:
            self.file = location["file"]
        if "line" in location:
            self.line = location["line"]

    def file_of(self, node):
        self.read(node.get("loc"))
        self.read(node.get("range", {}).get("begin"))
        here = self.file
        node["line of the allow list test"] = self.line
        self.read(node.get("range", {}).get("end"))
        return here


def walk(node, locations, visit, parents):
    if not isinstance(node, dict):
        return
    here = locations.file_of(node)
    visit(node, here, parents)
    parents.append(node)
    for child in node.get("inner", []) or []:
        walk(child, locations, visit, parents)
    parents.pop()


def type_of(node):
    return (node or {}).get("type", {}).get("qualType", "")


def unwrapped(node):
    while node.get("kind") in WRAPPERS and node.get("inner"):
        node = node["inner"][0]
    return node


def is_pointer(node):
    return type_of(node).rstrip().endswith("*")


def main():
    arguments = [a for a in sys.argv[1:] if a != "--print"]
    show = "--print" in sys.argv
    ast, ported_file, allow_file = arguments
    ported = [line.strip() for line in open(ported_file) if line.strip() and not line.startswith("#")]
    allowed = {tuple(line.rstrip("\n").split("\t")) for line in open(allow_file)
               if line.strip() and not line.startswith("#")}
    documents = documents_of(open(ast).read())

    def is_ported(file):
        return file is not None and any(file.endswith(header) for header in ported)

    def is_core(file):
        return file is not None and file.endswith(CORE)

    declared_in = {}

    records_of_this_tree = set()

    def remember(node, here, parents):
        if "id" in node and node.get("kind", "").endswith("Decl"):
            declared_in[node["id"]] = here
        if node.get("kind") == "CXXRecordDecl" and "name" in node and (is_core(here) or is_ported(here)):
            records_of_this_tree.add(node["name"])

    locations = Locations()
    for document in documents:
        walk(document, locations, remember, [])

    used, faults = {}, []

    def use(key, here, node):
        used.setdefault(key, "%s:%s" % (here, node["line of the allow list test"]))

    sources = {}

    def text_of(node, here, last_token_only):
        """The text of a node that clang gives no name: its last token, or its text up to the first bracket."""
        text = sources.setdefault(here, open(here, encoding="utf-8").read().encode())
        begin, end = node["range"]["begin"], node["range"]["end"]
        begin, end = begin.get("expansionLoc", begin), end.get("expansionLoc", end)
        if last_token_only:
            return text[end["offset"]:end["offset"] + end["tokLen"]].decode()
        whole = text[begin["offset"]:end["offset"] + end["tokLen"]].decode()
        return " ".join(whole.replace("{", "(").split("(")[0].split())

    def of_this_tree(identifier):
        file = declared_in.get(identifier)
        return is_core(file) or is_ported(file)

    def visit(node, here, parents):
        if not is_ported(here):
            return
        kind = node.get("kind", "")
        place = "%s:%s" % (here, node["line of the allow list test"])
        if kind == "CStyleCastExpr" and parents and parents[-1].get("kind") == "SubstNonTypeTemplateParmExpr":
            return
        if kind in REFUSED_KINDS:
            faults.append("%s: %s" % (place, REFUSED_KINDS[kind]))
        elif kind in ("CXXRecordDecl", "RecordDecl") and node.get("tagUsed") == "union":
            faults.append("%s: a union" % place)
        elif kind in ("BinaryOperator", "CompoundAssignOperator", "UnaryOperator"):
            operands = node.get("inner", [])
            if node.get("opcode") in POINTER_STEPS and (is_pointer(node) or any(is_pointer(o) for o in operands)):
                faults.append("%s: a pointer step with %s" % (place, node.get("opcode")))
            if (kind == "UnaryOperator" and node.get("opcode") == "*" and is_pointer(operands[0]) and
                    unwrapped(operands[0]).get("kind") != "CXXThisExpr"):
                faults.append("%s: a read through a pointer" % place)
        elif kind == "ImplicitCastExpr":
            cast = node.get("castKind")
            if cast in REFUSED_IMPLICIT_CASTS:
                faults.append("%s: an implicit cast of the kind %s" % (place, cast))
            if cast == "ArrayToPointerDecay" and unwrapped(node["inner"][0]).get("kind") != "StringLiteral":
                faults.append("%s: an array becomes a pointer" % place)
        elif kind in LISTED_CASTS:
            source = unwrapped(node["inner"][0]) if node.get("inner") else {}
            if kind == "CXXFunctionalCastExpr" and source.get("kind") in ("CXXConstructExpr", "InitListExpr",
                                                                         "CXXBindTemporaryExpr", "LambdaExpr"):
                return
            use(("cast", type_of(node), "", type_of(node["inner"][0]) if node.get("inner") else ""), here, node)
        elif kind in DEPENDENT_KINDS:
            name = node.get("member") or node.get("name") or text_of(node, here, kind == "UnresolvedMemberExpr")
            use(("dependent", "", name, ""), here, node)
        elif kind == "CXXConstructExpr":
            record = type_of(node).removeprefix("const ").removeprefix("cbor::").removeprefix("detail::").split("<")[0]
            if record in records_of_this_tree and not type_of(node).startswith("std::"):
                return
            use(("construct", type_of(node), "", node.get("ctorType", {}).get("qualType", "")), here, node)
        elif kind == "DeclRefExpr":
            referenced = node.get("referencedDecl", {})
            if referenced.get("kind") in ("FunctionDecl", "CXXMethodDecl") and not of_this_tree(referenced.get("id")):
                call = next((p for p in reversed(parents) if p.get("kind") not in WRAPPERS), {})
                if referenced.get("name") == "operator[]" and call.get("kind") == "CXXOperatorCallExpr":
                    container = type_of(call["inner"][1]) if len(call.get("inner", [])) > 1 else ""
                    use(("member", container, "operator[]", type_of(referenced)), here, node)
                    return
                use(("function", "", referenced.get("name", ""), type_of(referenced)), here, node)
        elif kind == "MemberExpr" and type_of(node) == "<bound member function type>":
            if of_this_tree(node.get("referencedMemberDecl")):
                return
            call = parents[-1] if parents else {}
            while call.get("kind") in WRAPPERS and len(parents) > 1:
                call = parents[parents.index(call) - 1]
            if call.get("kind") != "CXXMemberCallExpr":
                faults.append("%s: the member function %s is named and not called" % (place, node.get("name")))
                return
            base = type_of(node["inner"][0]) if node.get("inner") else ""
            signature = ", ".join(type_of(argument) for argument in call.get("inner", [])[1:])
            use(("member", base, node.get("name", ""), signature), here, node)

    locations = Locations()
    for document in documents:
        walk(document, locations, visit, [])

    for key in sorted(used):
        passes = key in allowed
        if show:
            print("%s\t%s\t%s" % ("allowed" if passes else "REFUSED", "\t".join(key), used[key]))
        if not passes:
            faults.append("%s: not on the allow list: %s" % (used[key], "\t".join(key)))
    for entry in sorted(allowed - set(used)):
        faults.append("the allow list holds an entry that no ported header uses: %s" % "\t".join(entry))
    for fault in faults:
        print("FAULT " + fault)
    print("allow list: %d ported headers, %d keys in use, %d faults" % (len(ported), len(used), len(faults)))
    return 1 if faults else 0


sys.exit(main())
