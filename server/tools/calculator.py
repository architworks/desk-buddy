"""Exact arithmetic. Language models guess at sums, so this does them properly."""

import ast
from decimal import Decimal, DecimalException

SUMS = {
    ast.Add: lambda a, b: a + b,
    ast.Sub: lambda a, b: a - b,
    ast.Mult: lambda a, b: a * b,
    ast.Div: lambda a, b: a / b,
}


def calculate(expression: str) -> str:
    """Work out a sum using numbers, brackets and + - * /. For 18% of 1499, write 1499 * 18 / 100."""
    if len(expression) > 200:
        return "That sum is too long."
    try:
        # ast.parse only reads the text into a tree. Nothing in it is ever run.
        answer = _work_out(ast.parse(expression, mode="eval").body)
    except ZeroDivisionError:
        return "You can't divide by zero."
    except (SyntaxError, ValueError, DecimalException, RecursionError, MemoryError):
        return "I can only do sums with numbers, brackets and + - * /."
    return f"{round(answer, 8).normalize():f}" if abs(answer) < 10**18 else f"{answer:.6E}"


def _work_out(node: ast.AST) -> Decimal:
    if isinstance(node, ast.Constant) and type(node.value) in (int, float):
        return Decimal(str(node.value))
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.USub, ast.UAdd)):
        value = _work_out(node.operand)
        return -value if isinstance(node.op, ast.USub) else value
    if isinstance(node, ast.BinOp) and type(node.op) in SUMS:
        return SUMS[type(node.op)](_work_out(node.left), _work_out(node.right))
    raise ValueError("not a plain sum")
