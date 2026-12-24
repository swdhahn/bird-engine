import 'dart:ffi' as ffi;

import 'package:ffi/ffi.dart';

import 'generated/math.dart';

/// Mirrors the native `BirdNetValue`.
final class NativeNetValue extends ffi.Struct {
  @ffi.Int64()
  external int integer;
  @ffi.Array(4)
  external ffi.Array<ffi.Double> parts;
  external ffi.Pointer<Utf8> text;
}

/// Mirrors the native `BirdNetType`.
final class NativeNetType extends ffi.Struct {
  @ffi.Int32()
  external int kind;
  @ffi.Int64()
  external int minimum;
  @ffi.Int64()
  external int maximum;
  @ffi.Float()
  external double low;
  @ffi.Float()
  external double high;
  @ffi.Float()
  external double precision;
}

/// Describes a value that travels between machines: a [NetVar], one argument
/// of a remote call, or one part of a player's input.
///
/// The engine checks every arriving value against its type before a script
/// sees it, and removes the player who sent anything malformed.
sealed class NetType<T extends Object> {
  const NetType();

  /// Engine-internal: describes this type to native code.
  void describe(NativeNetType out);

  /// Engine-internal: stores [value], borrowing memory from [allocator].
  void store(T value, NativeNetValue out, ffi.Allocator allocator);

  /// Engine-internal: reads a value that native code has validated.
  T load(NativeNetValue from);
}

/// A truth value, in 1 bit.
final class NetBool extends NetType<bool> {
  const NetBool();

  @override
  void describe(NativeNetType out) => out.kind = 0;
  @override
  void store(bool value, NativeNetValue out, ffi.Allocator allocator) =>
      out.integer = value ? 1 : 0;
  @override
  bool load(NativeNetValue from) => from.integer != 0;
}

/// An integer from [minimum] to [maximum], in as few bits as that range needs.
/// Values outside the range are errors.
final class NetInt extends NetType<int> {
  /// The range may span at most 2^32 values.
  const NetInt(this.minimum, this.maximum);

  final int minimum;
  final int maximum;

  @override
  void describe(NativeNetType out) => out
    ..kind = 1
    ..minimum = minimum
    ..maximum = maximum;
  @override
  void store(int value, NativeNetValue out, ffi.Allocator allocator) =>
      out.integer = value;
  @override
  int load(NativeNetValue from) => from.integer;
}

/// Range and precision that shrink a [NetFloat] or [NetVector3].
abstract mixin class _Quantized {
  void _describeRange(
      NativeNetType out, (double, double, double)? range) {
    if (range == null) return;
    final (low, high, precision) = range;
    if (!(precision > 0)) {
      throw ArgumentError.value(precision, 'precision', 'must be positive');
    }
    out
      ..low = low
      ..high = high
      ..precision = precision;
  }
}

/// A finite number: 32 bits at single precision, or fewer with a range.
final class NetFloat extends NetType<double> with _Quantized {
  const NetFloat() : _range = null;

  /// Clamps to the range and rounds to [precision]. From -1 to 1 with a
  /// precision of 0.01 costs 8 bits.
  const NetFloat.range(double minimum, double maximum, double precision)
      : _range = (minimum, maximum, precision);

  final (double, double, double)? _range;

  @override
  void describe(NativeNetType out) {
    out.kind = 2;
    _describeRange(out, _range);
  }

  @override
  void store(double value, NativeNetValue out, ffi.Allocator allocator) =>
      out.parts[0] = value;
  @override
  double load(NativeNetValue from) => from.parts[0];
}

/// Three finite numbers, each like a [NetFloat].
final class NetVector3 extends NetType<Vector3> with _Quantized {
  const NetVector3() : _range = null;

  /// Applies the range and [precision] to each axis.
  const NetVector3.range(double minimum, double maximum, double precision)
      : _range = (minimum, maximum, precision);

  final (double, double, double)? _range;

  @override
  void describe(NativeNetType out) {
    out.kind = 3;
    _describeRange(out, _range);
  }

  @override
  void store(Vector3 value, NativeNetValue out, ffi.Allocator allocator) {
    out.parts[0] = value.x;
    out.parts[1] = value.y;
    out.parts[2] = value.z;
  }

  @override
  Vector3 load(NativeNetValue from) =>
      Vector3(from.parts[0], from.parts[1], from.parts[2]);
}

/// A rotation, in 32 bits; accurate to about a fifth of a degree.
final class NetRotation extends NetType<Quaternion> {
  const NetRotation();

  @override
  void describe(NativeNetType out) => out.kind = 4;
  @override
  void store(Quaternion value, NativeNetValue out, ffi.Allocator allocator) {
    out.parts[0] = value.x;
    out.parts[1] = value.y;
    out.parts[2] = value.z;
    out.parts[3] = value.w;
  }

  @override
  Quaternion load(NativeNetValue from) =>
      Quaternion(from.parts[0], from.parts[1], from.parts[2], from.parts[3]);
}

/// Text of at most [maxBytes] bytes in UTF-8. For arguments of remote calls only.
final class NetText extends NetType<String> {
  /// [maxBytes] may not exceed 1000.
  const NetText(this.maxBytes);

  final int maxBytes;

  @override
  void describe(NativeNetType out) => out
    ..kind = 5
    ..maximum = maxBytes;
  @override
  void store(String value, NativeNetValue out, ffi.Allocator allocator) {
    // Native code would silently stop at the zero.
    if (value.contains('\x00')) {
      throw ArgumentError.value(value, 'value', 'contains a zero character');
    }
    out.text = value.toNativeUtf8(allocator: allocator);
  }

  @override
  String load(NativeNetValue from) => from.text.toDartString();
}

/// Engine-internal: native descriptions of [types].
ffi.Pointer<NativeNetType> describeNetTypes(
    List<NetType<Object>> types, Arena arena) {
  // The arena zeroes its memory. Never empty, so the pointer stays valid.
  final out = arena<NativeNetType>(types.length + 1);
  for (var i = 0; i < types.length; i++) {
    types[i].describe(out[i]);
  }
  return out;
}

/// Engine-internal: stores [values] into [out], checking their number and types.
void storeNetValues(List<NetType<Object>> types, List<Object> values,
    ffi.Pointer<NativeNetValue> out, ffi.Allocator allocator) {
  if (values.length != types.length) {
    throw ArgumentError('Expected ${types.length} values, got ${values.length}');
  }
  for (var i = 0; i < types.length; i++) {
    types[i].store(values[i], out[i], allocator);
  }
}

/// Engine-internal: reads one value for each of [types].
List<Object> loadNetValues(
        List<NetType<Object>> types, ffi.Pointer<NativeNetValue> from) =>
    [for (var i = 0; i < types.length; i++) types[i].load(from[i])];
