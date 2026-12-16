"""Conservative structural-net preflight for the production Verilog manifest.

This handles the current sources' ANSI and non-ANSI ports, named and
positional instances, and plain/selected/concatenated connection signals.
Not a complete Verilog parser; vendor megafunctions are left to Quartus.
"""
import re


def clean(text):
    return re.sub(
        r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"',
        lambda m: re.sub(r"[^\n]", " ", m.group()), text
    )


def skip_ws(text, pos):
    return pos + len(text[pos:]) - len(text[pos:].lstrip())


def parentheses(text, pos):
    if text[pos] != "(":
        raise ValueError(f"expected '(' near {text[pos:pos+30]}")
    depth = 1
    for end in range(pos + 1, len(text)):
        if text[end] == "(":
            depth += 1
        elif text[end] == ")":
            depth -= 1
            if depth == 0:
                return text[pos+1:end], end+1
    raise ValueError("unbalanced parentheses")


def fields(text):
    """Split top-level comma lists without splitting selectors/concatenations."""
    start = depth = 0
    for i, char in enumerate(text):
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth -= 1
        elif char == "," and depth == 0:
            yield text[start:i].strip()
            start = i+1
    yield text[start:].strip()


def decl_names(declaration):
    for field in fields(declaration):
        name = re.match(r"\s*(\w+)", field)
        if name:
            yield name.group(1)


def modules(manifest):
    result = {}
    for path in manifest:
        content = clean(path.read_text())
        for m in re.finditer(r"\bmodule\s+(\w+)\s*(?:#\s*)?", content):
            name = m[1]
            pos = m.end()
            if m.group().rstrip().endswith("#"):
                _, pos = parentheses(content, pos)
                pos = skip_ws(content, pos)
            header, pos = parentheses(content, pos)
            body = content[pos:content.index("endmodule", pos)]
            regs = set()
            ports = {}
            direction = None
            is_reg = False
            for field in fields(header):
                d = re.match(
                    r"(input|output|inout)\b\s*(?:(wire|reg)\b\s*)?"
                    r"(?:signed\b\s*)?(?:\[[^\]]*\]\s*)?(\w+)", field
                )
                if d:
                    direction, kind, port = d.groups()
                    is_reg = kind == "reg"
                else:
                    bare = re.match(r"\w+", field)
                    if not bare:
                        raise ValueError(f"{name}: unsupported port declaration {field}")
                    port = bare.group()
                ports[port] = direction
                if is_reg:
                    regs.add(port)
            # Legacy CPU and arithmetic modules use non-ANSI declarations.
            for d in re.finditer(
                r"\b(input|output|inout)\b\s*(?:(wire|reg)\b\s*)?"
                r"(?:signed\b\s*)?(?:\[[^\]]*\]\s*)?([^;]+);", body
            ):
                for port in decl_names(d[3]):
                    if port in ports:
                        ports[port] = d[1]
                        if d[2] == "reg":
                            regs.add(port)
            for d in re.finditer(
                r"\breg\b\s*(?:signed\b\s*)?(?:\[[^\]]*\]\s*)?([^;]+);", body
            ):
                regs.update(decl_names(d[1]))
            if not all(ports.values()):
                raise ValueError(f"{name}: unresolved port direction")
            if name in result:
                raise ValueError(f"duplicate module {name}")
            result[name] = (path, ports, regs, body)
    return result


def check_structural_nets(manifest):
    definitions = modules(manifest)
    errors = []
    instances = 0
    for name, (path, _, regs, body) in definitions.items():
        for child, (_, childports, _, _) in definitions.items():
            for m in re.finditer(r"\b" + re.escape(child) + r"\b\s*(?=[#\w])", body):
                pos = m.end()
                if body[pos] == "#":
                    pos = skip_ws(body, pos+1)
                    if body[pos] != "(":
                        continue
                    _, pos = parentheses(body, pos)
                    pos = skip_ws(body, pos)
                instance = re.match(r"(\w+)\s*\(", body[pos:])
                if not instance:
                    continue
                args, _ = parentheses(body, pos+instance.end()-1)
                instances += 1
                for index, arg in enumerate(fields(args)):
                    if not arg:
                        continue
                    named = re.fullmatch(r"\.(\w+)\s*\((.*)\)\s*", arg, re.S)
                    if named:
                        port, expression = named.groups()
                    else:
                        if index >= len(childports):
                            raise ValueError(f"{name}.{instance[1]}: too many connections")
                        port = list(childports)[index]
                        expression = arg
                    if port not in childports:
                        raise ValueError(f"{name}.{instance[1]}: unknown port {port}")
                    if childports[port] not in ("output", "inout"):
                        continue
                    # A register used as a selector index does not make the
                    # destination net itself a variable.
                    expression = re.sub(r"\[[^\]]+\]", "", expression)
                    for signal in re.findall(r"\b[A-Za-z_]\w*\b", expression):
                        if signal in regs:
                            errors.append(
                                f"{path.name}: {name}.{instance[1]}.{port} "
                                f"drives reg {signal}; output/inout requires a net"
                            )
        for m in re.finditer(r"\bassign\s+(\w+)\s*(?:\[[^\]]+\]\s*)?=", body):
            if m[1] in regs:
                errors.append(f"{path.name}: {name} continuously drives reg {m[1]}")
    if errors:
        raise AssertionError("\n".join(errors))
    return len(definitions), instances
