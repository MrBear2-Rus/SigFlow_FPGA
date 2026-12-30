"""Scope identity only; schema, authorization and evidence require separate checks."""
def same_pro_scope(left, right):
    if not isinstance(left, dict) or not isinstance(right, dict):
        return False
    for key in ('snapshot_id', 'target_id'):
        a, b = left.get(key), right.get(key)
        if not isinstance(a, str) or not isinstance(b, str) or not a or not b or a != b:
            return False
    return True
