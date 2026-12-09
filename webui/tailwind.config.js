/** @type {import('tailwindcss').Config} */
module.exports = {
  content: ["./app.html", "./src/**/*.{html,js,jsx}"],
  theme: {
    extend: {
      colors: { primary: "#6366f1" },
      borderRadius: { xl: "12px" },
    },
  },
  plugins: [],
};
