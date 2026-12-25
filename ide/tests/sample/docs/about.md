# About the sample

This program adds up the **areas** of some shapes. The code is in
[the main file](../source/main.tempra), and there is also [a picture](picture.png).

## Shapes

1. Circles, whose area is `3 * radius * radius`
2. Squares
   - small ones
   - large ones

> A shape without an area does not count.

| Name | What it has | Sides |
|---|---|---|
| `Circle` | A radius, and a very long explanation that does not fit into one line of a table that is only as wide as a page | 0 |
| `Square` | A side | 4 |

```tempra
val list = shapes.makeShapes(3);
```
