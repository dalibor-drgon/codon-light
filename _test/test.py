def main():
    # Generate first 10 fibonacci numbers
    fibs = []
    a, b = 0, 1

    for i in range(10):
        fibs.append(a)
        a, b = b, a + b

    # Print all fibonacci numbers
    print("First 10 Fibonacci numbers:")
    for fib in fibs:
        print(fib)
    print(f"{len(fibs)}:", fibs)
    raise ValueError("Hell")

if __name__ == "__main__":
    main()
